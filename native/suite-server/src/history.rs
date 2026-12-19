use crate::configs::{atomic_write_file, now_ms};
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

#[derive(Clone, Copy)]
struct Sample {
    ts: i64,
    bpm: i64,
}

struct HistoryInner {
    points: Vec<Sample>,
    pending: Vec<Sample>,
    disk_rows: usize,
    epoch: u64,
    cached_all_key: (u64, usize, i64, i64, i64),
    cached_all_json: String,
}

pub struct HistoryStore {
    history_dir: PathBuf,
    history_file: PathBuf,
    max_points: usize,
    inner: Mutex<HistoryInner>,
}

/// Ultra-fast branchless ASCII integer/float-prefix parser (zero UTF-8 validation, zero allocation).
#[inline(always)]
fn parse_ascii_i64_fast(bytes: &[u8]) -> Option<i64> {
    let mut start = 0usize;
    let mut end = bytes.len();
    while start < end && bytes[start] <= b' ' {
        start += 1;
    }
    while end > start && bytes[end - 1] <= b' ' {
        end -= 1;
    }
    if start >= end {
        return None;
    }
    let slice = &bytes[start..end];
    let mut val: i64 = 0;
    let mut seen_digit = false;
    let mut i = 0usize;
    while i < slice.len() {
        let b = slice[i];
        if b.is_ascii_digit() {
            val = val.wrapping_mul(10).wrapping_add((b - b'0') as i64);
            seen_digit = true;
            i += 1;
        } else if b == b'.' {
            // Round half-up on optional fractional part (e.g. "98.6")
            if i + 1 < slice.len() && slice[i + 1] >= b'5' && slice[i + 1] <= b'9' {
                val += 1;
            }
            // Validate remaining chars are digits
            let mut j = i + 1;
            while j < slice.len() {
                if !slice[j].is_ascii_digit() {
                    return None;
                }
                j += 1;
            }
            break;
        } else {
            return None;
        }
    }
    if seen_digit { Some(val) } else { None }
}

impl HistoryStore {
    pub fn new(history_dir: PathBuf, max_points: usize) -> Self {
        let history_file = history_dir.join("pulse-history.csv");
        let store = Self {
            history_dir,
            history_file,
            max_points,
            inner: Mutex::new(HistoryInner {
                points: Vec::with_capacity(4096),
                pending: Vec::with_capacity(64),
                disk_rows: 0,
                epoch: 0,
                cached_all_key: (u64::MAX, 0, 0, 0, 0),
                cached_all_json: String::new(),
            }),
        };
        store.load();
        store
    }

    pub fn load(&self) {
        let Ok(raw) = fs::read(&self.history_file) else {
            return;
        };
        let mut loaded = Vec::with_capacity((raw.len() / 18).max(16));
        let mut start = 0usize;
        for nl in memchr::memchr_iter(b'\n', &raw) {
            let line = &raw[start..nl];
            start = nl + 1;
            if let Some(comma) = memchr::memchr(b',', line) {
                if comma > 0 {
                    if let (Some(ts), Some(bpm)) = (
                        parse_ascii_i64_fast(&line[..comma]),
                        parse_ascii_i64_fast(&line[comma + 1..]),
                    ) {
                        if ts > 0 && (20..=260).contains(&bpm) {
                            loaded.push(Sample { ts, bpm });
                        }
                    }
                }
            }
        }
        if start < raw.len() {
            let line = &raw[start..];
            if let Some(comma) = memchr::memchr(b',', line) {
                if comma > 0 {
                    if let (Some(ts), Some(bpm)) = (
                        parse_ascii_i64_fast(&line[..comma]),
                        parse_ascii_i64_fast(&line[comma + 1..]),
                    ) {
                        if ts > 0 && (20..=260).contains(&bpm) {
                            loaded.push(Sample { ts, bpm });
                        }
                    }
                }
            }
        }
        let disk_rows = loaded.len();
        let points = if loaded.len() > self.max_points {
            loaded.split_off(loaded.len() - self.max_points)
        } else {
            loaded
        };
        let mut inner = self.inner.lock().unwrap();
        inner.disk_rows = disk_rows;
        inner.points = points;
    }

    pub fn append(&self, ts: i64, bpm: i64) {
        if ts <= 0 || bpm <= 0 {
            return;
        }
        let should_flush = {
            let mut inner = self.inner.lock().unwrap();
            let pt = Sample { ts, bpm };
            inner.points.push(pt);
            inner.pending.push(pt);
            if inner.points.len() > self.max_points {
                let drop_n = inner.points.len() - self.max_points;
                inner.points.drain(0..drop_n);
            }
            inner.pending.len() >= 20
        };
        if should_flush {
            self.flush();
        }
    }

    pub fn flush(&self) {
        let (rows, compact_snapshot) = {
            let mut inner = self.inner.lock().unwrap();
            if inner.pending.is_empty() {
                return;
            }
            let rows = std::mem::take(&mut inner.pending);
            let need_compact = inner.disk_rows + rows.len() >= self.max_points + 2000;
            if need_compact {
                inner.disk_rows = inner.points.len();
                (rows, Some(inner.points.clone()))
            } else {
                inner.disk_rows += rows.len();
                (rows, None)
            }
        };
        let _ = fs::create_dir_all(&self.history_dir);
        if let Some(all_pts) = compact_snapshot {
            let mut out = String::with_capacity(all_pts.len() * 19);
            let mut b1 = itoa::Buffer::new();
            let mut b2 = itoa::Buffer::new();
            for p in all_pts {
                out.push_str(b1.format(p.ts));
                out.push(',');
                out.push_str(b2.format(p.bpm));
                out.push('\n');
            }
            atomic_write_file(&self.history_dir, &self.history_file, &out);
        } else if let Ok(mut f) = OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.history_file)
        {
            let mut out = String::with_capacity(rows.len() * 19);
            let mut b1 = itoa::Buffer::new();
            let mut b2 = itoa::Buffer::new();
            for p in rows {
                out.push_str(b1.format(p.ts));
                out.push(',');
                out.push_str(b2.format(p.bpm));
                out.push('\n');
            }
            let _ = f.write_all(out.as_bytes());
        }
    }

    pub fn clear(&self) {
        {
            let mut inner = self.inner.lock().unwrap();
            inner.epoch = inner.epoch.wrapping_add(1);
            inner.points.clear();
            inner.pending.clear();
            inner.disk_rows = 0;
            inner.cached_all_key = (u64::MAX, 0, 0, 0, 0);
            inner.cached_all_json.clear();
        }
        let _ = fs::remove_file(&self.history_file);
    }

    pub fn query_json_cached(
        &self,
        range_raw: &str,
        max_output_points: usize,
        end_ms_param: Option<i64>,
        mid_th: i64,
        high_th: i64,
    ) -> String {
        let trimmed = range_raw.trim();
        let norm_buf: String;
        let norm = if trimmed.is_empty() {
            "all"
        } else if trimmed.bytes().all(|b| !b.is_ascii_uppercase()) {
            trimmed
        } else {
            norm_buf = trimmed.to_ascii_lowercase();
            norm_buf.as_str()
        };
        let mut inner = self.inner.lock().unwrap();
        if norm == "all" && max_output_points == 420 && end_ms_param.is_none() {
            let tail_ts = inner.points.last().map(|p| p.ts).unwrap_or(0);
            let key = (inner.epoch, inner.points.len(), tail_ts, mid_th, high_th);
            if key == inner.cached_all_key && !inner.cached_all_json.is_empty() {
                return inner.cached_all_json.clone();
            }
            let txt = build_query_json(
                &inner.points,
                norm,
                max_output_points,
                end_ms_param,
                mid_th,
                high_th,
            );
            inner.cached_all_key = key;
            inner.cached_all_json = txt.clone();
            return txt;
        }
        build_query_json(
            &inner.points,
            norm,
            max_output_points,
            end_ms_param,
            mid_th,
            high_th,
        )
    }

    /// Uncached direct full-corpus benchmark helper.
    pub fn bench_query_uncached(&self, range: &str, end_ms: Option<i64>, mid_th: i64, high_th: i64) -> usize {
        let inner = self.inner.lock().unwrap();
        build_query_json(&inner.points, range, 420, end_ms, mid_th, high_th).len()
    }
}

#[inline(always)]
fn tier_code(bpm: i64, mid_th: i64, high_th: i64) -> u8 {
    if bpm >= high_th {
        2
    } else if bpm >= mid_th {
        1
    } else {
        0
    }
}

#[inline(always)]
fn tier_str(t: u8) -> &'static str {
    match t {
        2 => "high",
        1 => "mid",
        _ => "low",
    }
}

struct HistEvent {
    ts: i64,
    bpm: i64,
    tier: u8,
    kind: &'static str,
    title_static: &'static str,
    resume_sec: i64, // > 0 when kind == "RESUME"
}

/// Zero-AST direct JSON builder (no serde_json::Value allocations!).
fn build_query_json(
    points: &[Sample],
    norm: &str,
    max_output_points: usize,
    end_ms_param: Option<i64>,
    mid_th: i64,
    high_th: i64,
) -> String {
    let cur_ms = now_ms();
    let win_ms: Option<i64> = match norm {
        "10m" => Some(600_000),
        "30m" => Some(1_800_000),
        "1h" => Some(3_600_000),
        "6h" => Some(21_600_000),
        _ => None,
    };
    let total_count = points.len();
    let earliest_ts = points.first().map(|p| p.ts).unwrap_or(0);
    let latest_ts = points.last().map(|p| p.ts).unwrap_or(0);

    let window_end = match win_ms {
        Some(_) => match end_ms_param {
            Some(e) if e > 0 => e.min(cur_ms),
            _ => cur_ms,
        },
        None => latest_ts,
    };
    let window_start = match win_ms {
        Some(w) => window_end - w,
        None => earliest_ts,
    };
    let start_idx = if win_ms.is_some() {
        points.partition_point(|p| p.ts < window_start)
    } else {
        0
    };
    let end_idx = if win_ms.is_some() {
        points.partition_point(|p| p.ts <= window_end)
    } else {
        total_count
    };
    let total = end_idx.saturating_sub(start_idx);

    let mut ib = itoa::Buffer::new();
    if total == 0 {
        let mut out = String::with_capacity(280);
        out.push_str("{\"ok\":true,\"range\":\"");
        out.push_str(norm);
        out.push_str("\",\"totalCount\":");
        out.push_str(ib.format(total_count));
        out.push_str(",\"earliestTs\":");
        out.push_str(ib.format(earliest_ts));
        out.push_str(",\"latestTs\":");
        out.push_str(ib.format(latest_ts));
        out.push_str(",\"windowStart\":");
        out.push_str(ib.format(window_start));
        out.push_str(",\"windowEnd\":");
        out.push_str(ib.format(window_end));
        out.push_str(",\"summary\":{\"count\":0,\"minBpm\":0,\"minTs\":0,\"maxBpm\":0,\"maxTs\":0,\"avgBpm\":0,\"firstTs\":0,\"lastTs\":0,\"lowPct\":0,\"midPct\":0,\"highPct\":0},\"points\":[],\"events\":[]}");
        return out;
    }

    let slice = &points[start_idx..end_idx];
    let mut min_bpm = i64::MAX;
    let mut min_ts = 0i64;
    let mut max_bpm = i64::MIN;
    let mut max_ts = 0i64;
    let mut sum = 0i64;
    let mut low = 0usize;
    let mut mid = 0usize;
    for p in slice {
        sum += p.bpm;
        if p.bpm < min_bpm {
            min_bpm = p.bpm;
            min_ts = p.ts;
        }
        if p.bpm > max_bpm {
            max_bpm = p.bpm;
            max_ts = p.ts;
        }
        match tier_code(p.bpm, mid_th, high_th) {
            0 => low += 1,
            1 => mid += 1,
            _ => {}
        }
    }
    let low_pct = ((low as f64 * 100.0) / total as f64).round() as i64;
    let mid_pct = ((mid as f64 * 100.0) / total as f64).round() as i64;
    let high_pct = (100 - low_pct - mid_pct).max(0);
    let avg_bpm = (sum as f64 / total as f64).round() as i64;

    let mut curve: Vec<Sample> = Vec::with_capacity(max_output_points.min(total) + 2);
    if total > max_output_points && max_output_points >= 4 {
        let buckets = (max_output_points / 2).max(1);
        for b in 0..buckets {
            let b_start = (b * total) / buckets;
            let b_end = (((b + 1) * total) / buckets).min(total);
            if b_start >= b_end {
                continue;
            }
            let mut mn = slice[b_start];
            let mut mx = slice[b_start];
            for p in &slice[b_start + 1..b_end] {
                if p.bpm < mn.bpm {
                    mn = *p;
                }
                if p.bpm > mx.bpm {
                    mx = *p;
                }
            }
            if mn.ts == mx.ts {
                curve.push(mn);
            } else if mn.ts < mx.ts {
                curve.push(mn);
                curve.push(mx);
            } else {
                curve.push(mx);
                curve.push(mn);
            }
        }
        let last_pt = slice[total - 1];
        if curve.last().map(|p| p.ts) != Some(last_pt.ts) {
            curve.push(last_pt);
        }
    } else {
        curve.extend_from_slice(slice);
    }

    let crosses = |bpm: i64, cur_t: u8, nxt_t: u8| -> bool {
        if nxt_t == cur_t {
            return false;
        }
        if cur_t == 0 && nxt_t == 1 {
            return bpm >= mid_th + 2;
        }
        if cur_t == 1 && nxt_t == 0 {
            return bpm <= mid_th - 3;
        }
        if nxt_t == 2 {
            return bpm >= high_th + 1;
        }
        if cur_t == 2 {
            return bpm <= high_th - 3;
        }
        true
    };

    let mut events: Vec<HistEvent> = Vec::with_capacity(64);
    let first_pt = slice[0];
    let mut prev_tier = tier_code(first_pt.bpm, mid_th, high_th);
    events.push(HistEvent {
        ts: first_pt.ts,
        bpm: first_pt.bpm,
        tier: prev_tier,
        kind: "START",
        title_static: "开始采集",
        resume_sec: 0,
    });
    let mut pending_tier: u8 = 255;
    let mut pending_count = 0usize;
    let mut last_trans_ts = first_pt.ts;
    let mut last_check_ts = first_pt.ts;
    let mut added_peak = first_pt.ts == max_ts;
    let mut added_min = first_pt.ts == min_ts;

    for i in 1..slice.len() {
        let prev_pt = slice[i - 1];
        let p = slice[i];
        let t = tier_code(p.bpm, mid_th, high_th);
        let gap_ms = p.ts - prev_pt.ts;
        if gap_ms > 30_000 {
            let sec = (gap_ms as f64 / 1000.0).round() as i64;
            events.push(HistEvent {
                ts: p.ts,
                bpm: p.bpm,
                tier: t,
                kind: "RESUME",
                title_static: "",
                resume_sec: sec,
            });
            prev_tier = t;
            pending_tier = 255;
            pending_count = 0;
            last_check_ts = p.ts;
        }
        if !added_peak && p.ts == max_ts && max_bpm > min_bpm {
            added_peak = true;
            events.push(HistEvent {
                ts: p.ts,
                bpm: p.bpm,
                tier: t,
                kind: "PEAK",
                title_static: if t == 2 { "残局最高峰值" } else { "时段最高心率" },
                resume_sec: 0,
            });
        }
        if !added_min && p.ts == min_ts && max_bpm > min_bpm {
            added_min = true;
            events.push(HistEvent {
                ts: p.ts,
                bpm: p.bpm,
                tier: t,
                kind: "LOW",
                title_static: "最低平静点",
                resume_sec: 0,
            });
        }
        if t != prev_tier {
            pending_count = if pending_tier == t { pending_count + 1 } else { 1 };
            pending_tier = t;
            if (crosses(p.bpm, prev_tier, t) || pending_count >= 2) && p.ts - last_trans_ts >= 10_000 {
                last_trans_ts = p.ts;
                last_check_ts = p.ts;
                let (kind, title) = match t {
                    2 => ("TIER_HIGH", "进入高能爆表"),
                    1 => (
                        "TIER_MID",
                        if prev_tier == 0 {
                            "进入对枪升温"
                        } else {
                            "回落至对枪区"
                        },
                    ),
                    _ => ("TIER_LOW", "回落冷静区间"),
                };
                events.push(HistEvent {
                    ts: p.ts,
                    bpm: p.bpm,
                    tier: t,
                    kind,
                    title_static: title,
                    resume_sec: 0,
                });
                prev_tier = t;
                pending_tier = 255;
                pending_count = 0;
            }
        } else {
            pending_tier = 255;
            pending_count = 0;
            if p.ts - last_check_ts >= 300_000 {
                last_check_ts = p.ts;
                events.push(HistEvent {
                    ts: p.ts,
                    bpm: p.bpm,
                    tier: t,
                    kind: "TICK",
                    title_static: "持续记录中",
                    resume_sec: 0,
                });
            }
        }
    }

    let tail_pt = slice[total - 1];
    if events.last().map(|e| e.ts) != Some(tail_pt.ts) {
        events.push(HistEvent {
            ts: tail_pt.ts,
            bpm: tail_pt.bpm,
            tier: tier_code(tail_pt.bpm, mid_th, high_th),
            kind: "LATEST",
            title_static: "最新心率",
            resume_sec: 0,
        });
    }
    events.sort_unstable_by(|a, b| b.ts.cmp(&a.ts));
    if events.len() > 60 {
        events.truncate(60);
    }

    let mut out = String::with_capacity(320 + curve.len() * 34 + events.len() * 96);
    out.push_str("{\"ok\":true,\"range\":\"");
    out.push_str(norm);
    out.push_str("\",\"totalCount\":");
    out.push_str(ib.format(total_count));
    out.push_str(",\"earliestTs\":");
    out.push_str(ib.format(earliest_ts));
    out.push_str(",\"latestTs\":");
    out.push_str(ib.format(latest_ts));
    out.push_str(",\"windowStart\":");
    out.push_str(ib.format(window_start));
    out.push_str(",\"windowEnd\":");
    out.push_str(ib.format(window_end));
    out.push_str(",\"summary\":{\"count\":");
    out.push_str(ib.format(total));
    out.push_str(",\"minBpm\":");
    out.push_str(ib.format(min_bpm));
    out.push_str(",\"minTs\":");
    out.push_str(ib.format(min_ts));
    out.push_str(",\"maxBpm\":");
    out.push_str(ib.format(max_bpm));
    out.push_str(",\"maxTs\":");
    out.push_str(ib.format(max_ts));
    out.push_str(",\"avgBpm\":");
    out.push_str(ib.format(avg_bpm));
    out.push_str(",\"firstTs\":");
    out.push_str(ib.format(slice[0].ts));
    out.push_str(",\"lastTs\":");
    out.push_str(ib.format(slice[total - 1].ts));
    out.push_str(",\"lowPct\":");
    out.push_str(ib.format(low_pct));
    out.push_str(",\"midPct\":");
    out.push_str(ib.format(mid_pct));
    out.push_str(",\"highPct\":");
    out.push_str(ib.format(high_pct));
    out.push_str("},\"points\":[");
    for (idx, p) in curve.iter().enumerate() {
        if idx > 0 {
            out.push(',');
        }
        out.push_str("{\"ts\":");
        out.push_str(ib.format(p.ts));
        out.push_str(",\"bpm\":");
        out.push_str(ib.format(p.bpm));
        out.push('}');
    }
    out.push_str("],\"events\":[");
    for (idx, ev) in events.iter().enumerate() {
        if idx > 0 {
            out.push(',');
        }
        out.push_str("{\"ts\":");
        out.push_str(ib.format(ev.ts));
        out.push_str(",\"bpm\":");
        out.push_str(ib.format(ev.bpm));
        out.push_str(",\"tier\":\"");
        out.push_str(tier_str(ev.tier));
        out.push_str("\",\"kind\":\"");
        out.push_str(ev.kind);
        out.push_str("\",\"title\":\"");
        if ev.kind == "RESUME" {
            out.push_str("中断 ");
            out.push_str(ib.format(ev.resume_sec));
            out.push_str("s 后恢复采集");
        } else {
            out.push_str(ev.title_static);
        }
        out.push_str("\"}");
    }
    out.push_str("]}");
    out
}
