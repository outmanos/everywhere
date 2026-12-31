//! Local time by the rules of a time zone: a date in July is read and shown in summer time in December too.

/// When the distance from UTC changes, and to what.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Zone {
    /// `(from this second since 1970 on, seconds east of UTC)`, in order.
    changes: Vec<(i64, i64)>,
}

impl Zone {
    /// The same distance all the time.
    pub fn fixed(offset: i64) -> Self {
        Self { changes: vec![(i64::MIN, offset)] }
    }

    /// The zone whose distance from UTC at a moment (seconds since 1970) `offset_at` tells, from 1970 to 2100; before
    /// and after, it is as at the ends.
    pub fn from_rules(offset_at: impl Fn(i64) -> i64) -> Self {
        const DAY: i64 = 86_400;
        let mut last = offset_at(0);
        let mut changes = vec![(i64::MIN, last)];
        for day in 1..=130 * 366 {
            let here = offset_at(day * DAY);
            if here != last {
                let (mut before, mut from) = ((day - 1) * DAY, day * DAY);
                while from - before > 1 {
                    let middle = before + (from - before) / 2;
                    if offset_at(middle) == here { from = middle } else { before = middle }
                }
                changes.push((from, here));
                last = here;
            }
        }
        Self { changes }
    }

    /// Seconds east of UTC at `unix`.
    pub fn offset(&self, unix: i64) -> i64 {
        let next = self.changes.partition_point(|&(from, _)| from <= unix);
        self.changes[next.saturating_sub(1)].1
    }

    /// The moment that `local`, counted in seconds as if 1970 had begun in local time, stands for. One that comes twice
    /// is the first, one that is left out is as much later.
    pub fn utc(&self, local: i64) -> i64 {
        let early = local - self.offset(local - 86_400);
        if self.offset(early) == self.offset(local - 86_400) {
            return early;
        }
        let late = local - self.offset(local + 86_400);
        if self.offset(late) == self.offset(local + 86_400) { late } else { early }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// One hour east, two from 2026-03-29 01:00 UTC to 2026-10-25 01:00 UTC.
    fn paris() -> Zone {
        Zone::from_rules(|t| if (1_774_746_000..1_792_890_000).contains(&t) { 7200 } else { 3600 })
    }

    #[test]
    fn local_time_follows_the_rules() {
        let zone = paris();
        assert_eq!(zone.changes, [(i64::MIN, 3600), (1_774_746_000, 7200), (1_792_890_000, 3600)]);
        assert_eq!(
            [0, 1_774_745_999, 1_774_746_000, 1_792_890_000].map(|t| zone.offset(t)),
            [3600, 3600, 7200, 3600]
        );
        let spring = 1_774_746_000 + 3600; // 02:00 local, which is 03:00
        assert_eq!(zone.utc(spring - 1), 1_774_745_999);
        assert_eq!(zone.utc(spring + 1800), 1_774_746_000 + 1800, "02:30 does not exist: 03:30");
        assert_eq!(zone.utc(spring + 3600), 1_774_746_000);
        let autumn = 1_792_890_000 + 3600; // 02:00 local for the second time
        assert_eq!(zone.utc(autumn), 1_792_890_000 - 3600, "the first 02:00");
        assert_eq!(zone.utc(autumn + 3600), 1_792_890_000 + 3600);
        assert_eq!(Zone::fixed(-60).utc(0), 60);
    }
}
