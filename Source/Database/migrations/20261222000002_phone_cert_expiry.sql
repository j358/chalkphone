-- When each phone's TLS certificate expires, so the web app can warn 60 days ahead (tls-and-srtp §3). Set when
-- the server signs one during phone setup; NULL until then. Only the latest certificate is tracked.
ALTER TABLE app.accounts ADD COLUMN cert_not_after timestamptz;
