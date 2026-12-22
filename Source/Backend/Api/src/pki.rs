//! Signs phones' certificate requests with the issuing CA (tls-and-srtp §3). The phone makes its key pair and
//! sends a request over USB; only its public key is used. Name, validity and usages are set here.

use std::path::Path;

use anyhow::{Context, bail};
use rcgen::{
    CertificateParams, CertificateSigningRequestParams, DistinguishedName, DnType, ExtendedKeyUsagePurpose, IsCa,
    Issuer, KeyPair, KeyUsagePurpose, SerialNumber,
};
use time::{Duration, OffsetDateTime};

use crate::error::{AppError, AppResult};

/// A phone certificate's life when the issuing CA outlasts it.
pub const PHONE_CERT_DAYS: i64 = 3 * 365;

pub struct Ca {
    issuer: Issuer<'static, KeyPair>,
    issuer_not_after: OffsetDateTime,
    /// The issuing CA's certificate, DER
    pub issuing_der: Vec<u8>,
    /// The ChalkPhone root's certificate, DER: what phones verify the server against
    pub root_der: Vec<u8>,
}

pub struct Signed {
    pub der: Vec<u8>,
    pub not_after: OffsetDateTime,
}

fn pem_der(path: &Path) -> anyhow::Result<Vec<u8>> {
    let text = std::fs::read_to_string(path).with_context(|| format!("reading {}", path.display()))?;
    let (_, pem) = x509_parser::pem::parse_x509_pem(text.as_bytes())
        .map_err(|e| anyhow::anyhow!("{}: not a PEM certificate: {e}", path.display()))?;
    Ok(pem.contents)
}

impl Ca {
    /// Loads the issuing CA (certificate and key, PEM, as `scripts/pki.sh issuing` writes them) and the root.
    pub fn load(issuing_cert: &Path, issuing_key: &Path, root_cert: &Path) -> anyhow::Result<Self> {
        let issuing_der = pem_der(issuing_cert)?;
        let root_der = pem_der(root_cert)?;
        let key_pem = zeroize::Zeroizing::new(
            std::fs::read_to_string(issuing_key).with_context(|| format!("reading {}", issuing_key.display()))?,
        );
        let key = KeyPair::from_pem(&key_pem).context("issuing CA key: expected a PEM PKCS#8 P-256 key")?;
        let (_, cert) = x509_parser::parse_x509_certificate(&issuing_der).context("parsing the issuing CA")?;
        if cert.public_key().raw != rcgen::PublicKeyData::subject_public_key_info(&key).as_slice() {
            bail!("the issuing CA key doesn't match its certificate");
        }
        if !cert.is_ca() {
            bail!("{} is not a CA certificate", issuing_cert.display());
        }
        let issuer_not_after = cert.validity().not_after.to_datetime();
        let issuer = Issuer::from_ca_cert_der(&issuing_der.clone().into(), key).context("loading the issuing CA")?;
        Ok(Ca { issuer, issuer_not_after, issuing_der, root_der })
    }

    pub fn not_after(&self) -> OffsetDateTime {
        self.issuer_not_after
    }

    /// Signs a phone's request: `CN=chalkphone-<number>`, client authentication only, 3 years but never past
    /// the issuing CA. The request's own name and extensions are ignored.
    // Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-008, FR-SEC-019] (the phone sends only a request; the server sets name, use and lifetime)
    pub fn sign_phone(&self, number: &str, csr_der: &[u8], now: OffsetDateTime) -> AppResult<Signed> {
        let bad = |why: &str| AppError::bad("bad_request", format!("certificate request: {why}"));
        let csr = CertificateSigningRequestParams::from_der(&csr_der.to_vec().into())
            .map_err(|e| bad(&format!("not a valid, signed request ({e})")))?;
        if csr.public_key.algorithm() != &rcgen::PKCS_ECDSA_P256_SHA256 {
            return Err(bad("the key must be ECDSA P-256"));
        }
        if now >= self.issuer_not_after - Duration::days(1) {
            return Err(anyhow::anyhow!("the issuing CA expires {}; replace it (pki.sh issuing)", self.issuer_not_after).into());
        }

        let mut dn = DistinguishedName::new();
        dn.push(DnType::OrganizationName, "ChalkPhone");
        dn.push(DnType::CommonName, format!("chalkphone-{number}"));
        let mut serial = [0u8; 16];
        rand::RngCore::fill_bytes(&mut rand::rngs::OsRng, &mut serial);
        serial[0] &= 0x7f; // positive
        let mut params = CertificateParams::default();
        params.distinguished_name = dn;
        params.serial_number = Some(SerialNumber::from_slice(&serial));
        params.not_before = now - Duration::minutes(5); // phones' clocks come from SNTP; allow a little skew
        params.not_after = (now + Duration::days(PHONE_CERT_DAYS)).min(self.issuer_not_after);
        params.is_ca = IsCa::ExplicitNoCa;
        params.key_usages = vec![KeyUsagePurpose::DigitalSignature];
        params.extended_key_usages = vec![ExtendedKeyUsagePurpose::ClientAuth];
        params.use_authority_key_identifier_extension = true;
        let not_after = params.not_after;
        let req = CertificateSigningRequestParams { params, public_key: csr.public_key };
        let cert = req.signed_by(&self.issuer).map_err(|e| anyhow::anyhow!("signing: {e}"))?;
        Ok(Signed { der: cert.der().to_vec(), not_after })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rcgen::{BasicConstraints, PKCS_ECDSA_P256_SHA256, PKCS_ED25519};
    use x509_parser::prelude::*;

    /// A root and an issuing CA as pki.sh makes them, written to a temp dir.
    fn ca(issuing_days: i64) -> (Ca, std::path::PathBuf) {
        let dir = std::env::temp_dir().join(format!("chalkphone-pki-{}", uuid::Uuid::new_v4()));
        std::fs::create_dir_all(&dir).unwrap();
        let root_key = KeyPair::generate_for(&PKCS_ECDSA_P256_SHA256).unwrap();
        let mut rp = CertificateParams::new(Vec::<String>::new()).unwrap();
        rp.distinguished_name.push(DnType::CommonName, "ChalkPhone Root CA");
        rp.is_ca = IsCa::Ca(BasicConstraints::Unconstrained);
        rp.key_usages = vec![KeyUsagePurpose::KeyCertSign, KeyUsagePurpose::CrlSign];
        let root = rp.self_signed(&root_key).unwrap();
        let root_issuer = Issuer::new(rp, root_key);
        let ik = KeyPair::generate_for(&PKCS_ECDSA_P256_SHA256).unwrap();
        let mut ip = CertificateParams::new(Vec::<String>::new()).unwrap();
        ip.distinguished_name.push(DnType::CommonName, "ChalkPhone Issuing CA");
        ip.is_ca = IsCa::Ca(BasicConstraints::Constrained(0));
        ip.key_usages = vec![KeyUsagePurpose::KeyCertSign, KeyUsagePurpose::CrlSign];
        ip.use_authority_key_identifier_extension = true;
        ip.not_after = OffsetDateTime::now_utc() + Duration::days(issuing_days);
        let issuing = ip.signed_by(&ik, &root_issuer).unwrap();
        std::fs::write(dir.join("root.crt"), root.pem()).unwrap();
        std::fs::write(dir.join("issuing.crt"), issuing.pem()).unwrap();
        std::fs::write(dir.join("issuing.key"), ik.serialize_pem()).unwrap();
        let ca = Ca::load(&dir.join("issuing.crt"), &dir.join("issuing.key"), &dir.join("root.crt")).unwrap();
        (ca, dir)
    }

    fn request(alg: &'static rcgen::SignatureAlgorithm, cn: &str, ca: bool) -> Vec<u8> {
        let key = KeyPair::generate_for(alg).unwrap();
        let mut p = CertificateParams::new(Vec::<String>::new()).unwrap();
        p.distinguished_name.push(DnType::CommonName, cn);
        if ca {
            p.is_ca = IsCa::Ca(BasicConstraints::Unconstrained);
        }
        p.serialize_request(&key).unwrap().der().to_vec()
    }

    // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008, FR-SEC-019] (name, use and lifetime come from the server; the chain verifies)
    #[test]
    fn signs_a_phone_request_on_the_servers_terms() {
        let (ca, dir) = ca(5 * 365);
        let now = OffsetDateTime::now_utc();
        // The phone asks to be a CA under another name; it gets neither.
        let s = ca.sign_phone("2749", &request(&PKCS_ECDSA_P256_SHA256, "evil", true), now).unwrap();
        let (_, c) = parse_x509_certificate(&s.der).unwrap();
        assert_eq!(c.subject().to_string(), "O=ChalkPhone, CN=chalkphone-2749");
        assert!(!c.is_ca());
        let eku = c.extended_key_usage().unwrap().unwrap().value;
        assert!(eku.client_auth && !eku.server_auth);
        assert_eq!((s.not_after - now).whole_days(), PHONE_CERT_DAYS);
        // Chained to the issuing CA by name and key id, as OpenSSL (Asterisk) checks it.
        let (_, issuing) = parse_x509_certificate(&ca.issuing_der).unwrap();
        assert_eq!(c.issuer(), issuing.subject());
        let ski = issuing.extensions().iter().find_map(|e| match e.parsed_extension() {
            ParsedExtension::SubjectKeyIdentifier(k) => Some(k.0.to_vec()),
            _ => None,
        });
        let aki = c.extensions().iter().find_map(|e| match e.parsed_extension() {
            ParsedExtension::AuthorityKeyIdentifier(a) => a.key_identifier.as_ref().map(|k| k.0.to_vec()),
            _ => None,
        });
        assert!(ski.is_some() && ski == aki);
        assert!(c.verify_signature(Some(issuing.public_key())).is_ok());
        std::fs::remove_dir_all(dir).unwrap();
    }

    // Tests: DS-SEC-002 (tls-front-door) [FR-SEC-008] (a phone certificate never outlives the issuing CA)
    #[test]
    fn never_outlives_the_issuing_ca() {
        let (ca, dir) = ca(100);
        let s = ca.sign_phone("2749", &request(&PKCS_ECDSA_P256_SHA256, "x", false), OffsetDateTime::now_utc()).unwrap();
        assert_eq!(s.not_after, ca.not_after());
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn refuses_bad_requests() {
        let (ca, dir) = ca(5 * 365);
        let now = OffsetDateTime::now_utc();
        assert!(ca.sign_phone("2749", b"not a request", now).is_err());
        assert!(ca.sign_phone("2749", &request(&PKCS_ED25519, "x", false), now).is_err());
        let mut tampered = request(&PKCS_ECDSA_P256_SHA256, "x", false);
        let i = tampered.len() - 10;
        tampered[i] ^= 1;
        assert!(ca.sign_phone("2749", &tampered, now).is_err());
        assert!(ca.sign_phone("2749", &request(&PKCS_ECDSA_P256_SHA256, "x", false), ca.not_after()).is_err());
        std::fs::remove_dir_all(dir).unwrap();
    }
}

/// Interop with OpenSSL, run by hand: PKI_INTEROP=<dir with issuing.crt, issuing.key, root.crt, phone.csr>
/// cargo test interop -- --ignored; writes phone.crt there for `openssl verify`.
#[cfg(test)]
#[test]
#[ignore]
fn interop() {
    let d = std::path::PathBuf::from(std::env::var("PKI_INTEROP").unwrap());
    let ca = Ca::load(&d.join("issuing.crt"), &d.join("issuing.key"), &d.join("root.crt")).unwrap();
    let csr = std::fs::read(d.join("phone.csr")).unwrap();
    let s = ca.sign_phone("2749", &csr, OffsetDateTime::now_utc()).unwrap();
    std::fs::write(d.join("phone.crt"), s.der).unwrap();
}
