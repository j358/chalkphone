//! Account numbers (data-model §2): random free numbers of the current length, 4 digits first, up to 7.

use rand::Rng;
use sqlx::{Postgres, Transaction};

pub const MIN_LEN: usize = 4;
pub const MAX_LEN: usize = 7;

pub fn is_number(s: &str) -> bool {
    (MIN_LEN..=MAX_LEN).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_digit()) && !s.starts_with('0')
}

pub fn is_speed_dial_code(s: &str) -> bool {
    (1..=3).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_digit())
}

fn capacity(len: usize) -> u64 {
    9 * 10u64.pow(len as u32 - 1)
}

/// The shortest length that still has at least half its numbers free; failing that, the shortest with any
/// free at all. `used[i]` counts issued numbers of length `MIN_LEN + i`.
// Verifies: DS-MGT-002 (data-model) [FR-MGT-012] (4 digits until they run short, then longer, up to 7)
pub fn choose_length(used: &[u64; MAX_LEN - MIN_LEN + 1]) -> Option<usize> {
    let lens = MIN_LEN..=MAX_LEN;
    let free = |len: usize| capacity(len).saturating_sub(used[len - MIN_LEN]);
    lens.clone()
        .find(|&len| free(len) * 2 >= capacity(len))
        .or_else(|| lens.clone().find(|&len| free(len) > 0))
}

pub fn random_number(len: usize, rng: &mut impl Rng) -> String {
    let first = rng.gen_range(1..=9u8);
    let mut s = String::with_capacity(len);
    s.push((b'0' + first) as char);
    for _ in 1..len {
        s.push((b'0' + rng.gen_range(0..=9u8)) as char);
    }
    s
}

/// Reserves a fresh number in `app.numbers` (never reused) and returns it.
pub async fn allocate(tx: &mut Transaction<'_, Postgres>) -> anyhow::Result<String> {
    let rows: Vec<(i32, i64)> =
        sqlx::query_as("SELECT length(number), count(*) FROM app.numbers GROUP BY 1").fetch_all(&mut **tx).await?;
    let mut used = [0u64; MAX_LEN - MIN_LEN + 1];
    for (len, n) in rows {
        if let Some(slot) = (len as usize).checked_sub(MIN_LEN).and_then(|i| used.get_mut(i)) {
            *slot = n as u64;
        }
    }
    let len = choose_length(&used).ok_or_else(|| anyhow::anyhow!("no account numbers left"))?;
    // At least half free (or the last stretch of 7 digits), so a few hundred tries is ample.
    for _ in 0..500 {
        let candidate = random_number(len, &mut rand::thread_rng());
        let inserted = sqlx::query("INSERT INTO app.numbers (number) VALUES ($1) ON CONFLICT DO NOTHING")
            .bind(&candidate)
            .execute(&mut **tx)
            .await?
            .rows_affected();
        if inserted == 1 {
            return Ok(candidate);
        }
    }
    anyhow::bail!("could not find a free {len}-digit number")
}

#[cfg(test)]
mod tests {
    use super::*;

    // Tests: DS-MGT-002 (data-model) [FR-MGT-012] (number format and length growth)
    #[test]
    fn number_format() {
        assert!(is_number("1000") && is_number("9999999"));
        assert!(!is_number("999") && !is_number("0123") && !is_number("10000000") && !is_number("12a4"));
        assert!(is_speed_dial_code("1") && is_speed_dial_code("099"));
        assert!(!is_speed_dial_code("") && !is_speed_dial_code("1000") && !is_speed_dial_code("1#"));
    }

    #[test]
    fn length_grows_when_under_half_free() {
        assert_eq!(choose_length(&[0, 0, 0, 0]), Some(4));
        assert_eq!(choose_length(&[4500, 0, 0, 0]), Some(4)); // exactly half free
        assert_eq!(choose_length(&[4501, 0, 0, 0]), Some(5));
        assert_eq!(choose_length(&[9000, 45001, 0, 0]), Some(6));
        assert_eq!(choose_length(&[9000, 90000, 900000, 8_999_999]), Some(7)); // last stretch
        assert_eq!(choose_length(&[9000, 90000, 900000, 9_000_000]), None);
    }

    #[test]
    fn random_numbers_are_valid() {
        let mut rng = rand::thread_rng();
        for len in MIN_LEN..=MAX_LEN {
            for _ in 0..200 {
                let n = random_number(len, &mut rng);
                assert_eq!(n.len(), len);
                assert!(is_number(&n), "{n}");
            }
        }
    }
}
