// Host side validation of the tsdb math, against the vendored copy of the header
// the build compiles (tests/tsdb_math.h, see the banner there).
//
// Build & run (no ESPHome/ESP-IDF needed):
//     g++ -std=c++17 -O2 -Wall -Wextra -I . tsdb_math_test.cpp -o tsdb_math_test
//     ./tsdb_math_test
//
// The geometry numbers asserted here are the ones quoted in
// docs/data_logging.md and in docs/components/tsdb.md: the int16_t encoding of a
// column, the bytes per record, records per block, the capacity of a
// `max_file_size` and the history that capacity buys at a given write interval.
// The shipped configuration (packages/tsdb.yaml) has five columns (checked
// below); the
// "shipped" numbers below are the 4-column ones with its 224KB budget.

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "tsdb_math.h"

using namespace esphome::tsdb::tsdbmath;

static int failures = 0;

static void check_close(const char *name, double actual, double expected, double eps = 1e-9) {
  const double scale = std::max(std::fabs(actual), std::fabs(expected));
  const bool ok =
      std::isfinite(actual) && std::isfinite(expected) && std::fabs(actual - expected) <= eps + 1e-9 * scale;
  std::printf("%-62s %-4s got=%.10g expected=%.10g\n", name, ok ? "OK" : "FAIL", actual, expected);
  if (!ok)
    failures++;
}

static void check_true(const char *name, bool ok) {
  std::printf("%-62s %s\n", name, ok ? "OK" : "FAIL");
  if (!ok)
    failures++;
}

static void check_nan(const char *name, double value) {
  const bool ok = std::isnan(value);
  std::printf("%-62s %s\n", name, ok ? "OK" : "FAIL");
  if (!ok)
    failures++;
}

// Retention of a capacity at a write interval. The header no longer carries this
// helper (the capacity arithmetic is what it owns), so the doc numbers are
// derived from the capacity and the interval right here.
static double history_seconds(double records, double interval_seconds) { return records * interval_seconds; }

int main() {
  std::printf("== int16 encoding (raw = round(value * scale + offset)) ==\n");
  check_close("encode(4821 ppm, scale 1)", encode(4821.0, 1.0), 4821);
  check_close("encode(21.4 degC, scale 10)", encode(21.4, 10.0), 214);
  check_close("encode(-40 degC, scale 10)", encode(-40.0, 10.0), -400);
  check_close("encode(70 RS/R0, scale 100)", encode(70.0, 100.0), 7000);
  check_close("encode(1.2345 ratio, scale 1000)", encode(1.2345, 1000.0), 1235);
  check_close("encode(3.300 V, scale 1000)", encode(3.3, 1000.0), 3300);
  check_close("encode(4821 ppm, scale 1, offset -100)", encode(4821.0, 1.0, -100.0), 4721);
  check_close("encode(32767, scale 1, offset 100) saturates", encode(32767.0, 1.0, 100.0), RAW_MAX);
  check_close("encode(-32700, scale 1, offset -100) saturates", encode(-32700.0, 1.0, -100.0), RAW_MIN);
  check_close("encode(1e6, scale 1) saturates at RAW_MAX", encode(1e6, 1.0), RAW_MAX);
  check_close("encode(NaN) is RAW_UNKNOWN", encode(NAN, 1.0), RAW_UNKNOWN);
  check_close("encode(INFINITY) is RAW_UNKNOWN", encode(INFINITY, 1.0), RAW_UNKNOWN);
  check_close("encode(1.0, scale 0) is RAW_UNKNOWN", encode(1.0, 0.0), RAW_UNKNOWN);

  std::printf("\n== decoding ==\n");
  check_close("decode(4821, scale 1)", decode(4821, 1.0), 4821.0);
  check_close("decode(214, scale 10)", decode(214, 10.0), 21.4);
  check_close("decode(7000, scale 100)", decode(7000, 100.0), 70.0);
  check_close("decode(encode(21.43, scale 10), scale 10) = 21.4", decode(encode(21.43, 10.0), 10.0), 21.4);
  check_nan("decode(RAW_UNKNOWN) is NaN", decode(RAW_UNKNOWN, 1.0));
  check_nan("decode(1, scale 0) is NaN", decode(1, 0.0));

  std::printf("\n== file geometry (esp_tsdb 2.4.3) ==\n");
  check_close("record_bytes(4 columns) = 4 + 4*2 (shipped)", record_bytes(4), 12);
  check_close("records_per_block(4) = (1024-8)/12 (shipped)", records_per_block(4), 84);
  check_close("record_bytes(6 columns) = 4 + 6*2", record_bytes(6), 16);
  check_close("records_per_block(6) = (1024-8)/16", records_per_block(6), 63);
  check_close("max_records_for_bytes(384KB, 4)", max_records_for_bytes(384 * 1024, 4), 32597);
  check_close("file_bytes_for(32088, 4) = index offset + blocks + index", file_bytes_for(32088, 4), 392872);

  std::printf("\n== retention ==\n");
  check_close("history_seconds(32088, 60 s)", history_seconds(32088, 60), 1925280);
  check_close("history_seconds(32088, 60 s) in days", history_seconds(32088, 60) / 86400.0, 22.2833, 1e-3);
  check_close("history_seconds(32088, 300 s) in days", history_seconds(32088, 300) / 86400.0, 111.4167, 1e-3);

  std::printf("\n== planning: capacity_for_bytes() keeps the file inside max_file_size ==\n");
  for (const uint32_t size_kb : {128u, 256u, 384u, 512u, 768u, 1024u}) {
    for (const uint32_t columns : {4u, 6u, 10u, 16u}) {
      const uint64_t budget = static_cast<uint64_t>(size_kb) * 1024;
      const uint32_t capacity = capacity_for_bytes(budget, columns);
      const uint32_t optimistic = max_records_for_bytes(budget, columns);
      const uint64_t bytes = file_bytes_for(capacity, columns);
      std::printf("   %uKB, %2u columns: %u records, %llu bytes (esp_tsdb macro says %u)\n", size_kb, columns, capacity,
                  static_cast<unsigned long long>(bytes), optimistic);
      char name[96];
      std::snprintf(name, sizeof(name), "   file_bytes_for(capacity(%uKB, %u columns)) <= %uKB", size_kb, columns,
                    size_kb);
      check_true(name, capacity > 0 && bytes <= budget);
      std::snprintf(name, sizeof(name), "   capacity(%uKB, %u columns) <= the optimistic macro", size_kb, columns);
      check_true(name, capacity <= optimistic);
    }
  }
  check_close("shipped: capacity_for_bytes(224KB, 4)", capacity_for_bytes(224 * 1024, 4), 18648);
  check_close("shipped: file at capacity is 228752 bytes", file_bytes_for(18648, 4), 228752);
  check_close("shipped: 224KB in days at 60 s", history_seconds(capacity_for_bytes(224 * 1024, 4), 60) / 86400.0, 12.95,
              1e-3);
  check_close("shipped: 224KB in days at 300 s", history_seconds(capacity_for_bytes(224 * 1024, 4), 300) / 86400.0,
              64.75, 1e-3);
  check_close("capacity_for_bytes(384KB, 4)", capacity_for_bytes(384 * 1024, 4), 32088);
  check_close("384KB: file at capacity is 392872 bytes", file_bytes_for(32088, 4), 392872);
  check_close("capacity_for_bytes(384KB, 4) in days at 60 s",
              history_seconds(capacity_for_bytes(384 * 1024, 4), 60) / 86400.0, 22.2833, 1e-3);
  check_close("capacity_for_bytes(384KB, 4) in days at 300 s",
              history_seconds(capacity_for_bytes(384 * 1024, 4), 300) / 86400.0, 111.4167, 1e-3);

  check_close("five columns (shipped): capacity_for_bytes(224KB, 5)", capacity_for_bytes(224 * 1024, 5), 15984);
  // The four budget rows of the table in docs/data_logging.md (four columns, the
  // shipped configuration).
  check_close("128KB budget -> 10584 records", capacity_for_bytes(128 * 1024, 4), 10584);
  check_close("128KB budget -> 130272 bytes", file_bytes_for(10584, 4), 130272);
  check_close("128KB budget -> 7.35 days at 60 s", history_seconds(10584, 60) / 86400.0, 7.35, 1e-3);
  check_close("256KB budget -> 21336 records", capacity_for_bytes(256 * 1024, 4), 21336);
  check_close("256KB budget -> 261576 bytes", file_bytes_for(21336, 4), 261576);
  check_close("256KB budget -> 14.8 days at 60 s", history_seconds(21336, 60) / 86400.0, 14.8167, 1e-3);
  check_close("768KB budget -> 64260 records", capacity_for_bytes(768 * 1024, 4), 64260);
  check_close("768KB budget -> 785744 bytes", file_bytes_for(64260, 4), 785744);
  check_close("768KB budget -> 44.6 days at 60 s", history_seconds(64260, 60) / 86400.0, 44.625, 1e-3);
  check_close("1MB budget -> 85764 records", capacity_for_bytes(1024 * 1024, 4), 85764);
  check_close("1MB budget -> 1048336 bytes", file_bytes_for(85764, 4), 1048336);
  check_close("1MB budget -> 59.6 days at 60 s", history_seconds(85764, 60) / 86400.0, 59.5583, 1e-3);

  std::printf("\n== timestamps and missing values ==\n");
  check_true("is_valid_timestamp(0) is false", !is_valid_timestamp(0));
  check_true("is_valid_timestamp(2026-09-25) is true", is_valid_timestamp(1790000000));
  check_true("is_valid_timestamp(2001-09-09) is true", is_valid_timestamp(MIN_VALID_TIMESTAMP));
  check_true("is_valid_timestamp(uptime 3600 s) is false", !is_valid_timestamp(3600));
  check_true("is_missing(NAN) is true", is_missing(NAN));
  check_true("is_missing(0.0f) is false (a real 0 ppm is a reading)", !is_missing(0.0f));

  std::printf("\n== CSV dump window ==\n");
  // The dump picks its window by *time* so the engine's query can seek to it in
  // O(log n) block reads (`tsdb_seek_start()` only runs while the start is later
  // than the oldest record); a count-based window that began at the oldest record
  // made every dump walk - and discard - the whole history first.
  const uint32_t now = 1790361000;
  const uint32_t long_history = 1789000000;  // far enough back that it never clamps
  check_close("dump_window_start(now, old, 60, 60 s, margin 1) is 1 h back",
              dump_window_start(now, long_history, 60, 60, 1), now - 3600);
  check_close("dump_window_start(..., margin 2) doubles the span", dump_window_start(now, long_history, 60, 60, 2),
              now - 7200);
  check_close("dump_window_start(...) is clamped to the oldest record", dump_window_start(now, now - 1000, 60, 60, 2),
              now - 1000);
  check_close("dump_window_start(...) never underflows below 1", dump_window_start(1000, 0, 60, 60, 2), 1);
  check_close("dump_window_start(...) stays clamped for a huge rows*days span",
              dump_window_start(now, 1700000000, 1000000, 86400, 4), 1700000000);
  check_true("dump_window_start(...) keeps the seek active for a young database",
             dump_window_start(now, long_history, 60, 60, 2) > long_history);
  // The margin over-provisions the window, so it can hold a few records more than
  // asked for; without the skip the dump would print the *oldest* of those.
  check_close("dump_skip(63, 60) skips the 3 oldest of the window", dump_skip(63, 60), 3);
  check_close("dump_skip(61, 60) skips 1 (the off-by-one case)", dump_skip(61, 60), 1);
  check_close("dump_skip(60, 60) skips nothing", dump_skip(60, 60), 0);
  check_close("dump_skip(37, 60) skips nothing (window holds fewer rows)", dump_skip(37, 60), 0);
  check_close("dump_skip(0, 60) skips nothing", dump_skip(0, 60), 0);
  check_true("dump_skip + rows == the window when the window is full", dump_skip(63, 60) + 60 == 63);
  // A gap in the history (`on_missing: skip` writes nothing while a sensor is out)
  // can leave the time-selected window short although older rows exist. The dump
  // then widens it once to the whole history, so it keeps its promise: the newest
  // `dump_rows` rows that are *stored*.
  check_true("a short window with older history is widened", dump_needs_widening(37, 60, now - 7200, long_history));
  check_true("a window holding 0 records is widened too", dump_needs_widening(0, 60, now - 3600, long_history));
  check_true("a window one row short is widened", dump_needs_widening(59, 60, now - 3600, long_history));
  check_true("a full window is not widened", !dump_needs_widening(60, 60, now - 3600, long_history));
  check_true("an over-provisioned window is not widened", !dump_needs_widening(121, 60, now - 7200, long_history));
  check_true("a window that already covers the whole history is not widened",
             !dump_needs_widening(37, 60, long_history, long_history));
  check_true("a database younger than the window is not widened (its rows all fit)",
             !dump_needs_widening(37, 60, 1, 0));
  // The widened range is the whole ring, so its record count is the `total_records`
  // the statistics already reported - 32064 at the shipped 384KB budget/4 columns:
  // the skip then trims it to the newest 60 of the *stored* rows.
  check_true("the widened skip comes from total_records (the shipped capacity)",
             dump_skip(32088, 60) == 32028 && dump_skip(32088, 60) + 60 == 32088);

  std::printf("\n== stored schema probe (recreate_on_schema_change) ==\n");
  // A failed open may only delete the history when the file's *own* header proves
  // a schema change: the first four bytes are TSDB_MAGIC "ETSD" (0x45545344,
  // little-endian on disk) and the column count is the byte at offset 8 -
  // offsetof(tsdb_header_t, num_params), which tsdb.cpp static_asserts.
  check_close("HEADER_COLUMNS_OFFSET is offsetof(tsdb_header_t, num_params)", HEADER_COLUMNS_OFFSET, 8);
  check_close("FILE_MAGIC is TSDB_MAGIC \"ETSD\"", FILE_MAGIC, 0x45545344);
  check_close("MAX_COLUMNS is TSDB_MAX_PARAMS", MAX_COLUMNS, 64);

  uint8_t header[HEADER_BYTES] = {};  // exactly sizeof(tsdb_header_t)
  header[0] = 0x44;                   // "ETSD" as the four bytes on disk
  header[1] = 0x53;
  header[2] = 0x54;
  header[3] = 0x45;
  header[HEADER_COLUMNS_OFFSET] = 6;
  check_close("a 6-column header reads as 6", stored_columns(header, HEADER_BYTES), 6);
  check_close("the probe needs only the first 9 bytes", stored_columns(header, HEADER_COLUMNS_OFFSET + 1), 6);
  check_close("a truncated header (8 bytes) is not proven", stored_columns(header, HEADER_COLUMNS_OFFSET), 0);
  check_close("an empty buffer is not proven", stored_columns(header, 0), 0);
  check_true("a null buffer is not proven", stored_columns(nullptr, HEADER_BYTES) == 0);
  check_true("stored 6 vs configured 4 is a schema change (the file may be recreated)",
             stored_columns(header, HEADER_BYTES) != 0 && stored_columns(header, HEADER_BYTES) != 4);
  header[HEADER_COLUMNS_OFFSET] = 4;
  check_true("stored 4 vs configured 4 is not (the file is kept)",
             !(stored_columns(header, HEADER_BYTES) != 0 && stored_columns(header, HEADER_BYTES) != 4));
  header[HEADER_COLUMNS_OFFSET] = 0;  // an implausible stored count
  check_close("a stored count of 0 is not proven", stored_columns(header, HEADER_BYTES), 0);
  header[HEADER_COLUMNS_OFFSET] = 65;  // above TSDB_MAX_PARAMS
  check_close("a stored count above TSDB_MAX_PARAMS is not proven", stored_columns(header, HEADER_BYTES), 0);
  header[HEADER_COLUMNS_OFFSET] = 4;
  header[0] = 0x00;  // some other file format
  check_close("a wrong magic is not proven (the file is kept)", stored_columns(header, HEADER_BYTES), 0);
  header[0] = 0xFF;  // an erased flash block
  check_close("a blank file is not proven (the file is kept)", stored_columns(header, HEADER_BYTES), 0);

  std::printf("\n== Aggregate ==\n");
  Aggregate empty;
  check_close("aggregate: empty count", empty.count(), 0);
  check_nan("aggregate: empty average is NaN", empty.average());
  check_nan("aggregate: empty min is NaN", empty.min());
  check_nan("aggregate: empty max is NaN", empty.max());
  empty.add_raw(RAW_UNKNOWN, 10.0);
  check_close("aggregate: a missing sample is not counted", empty.count(), 0);

  Aggregate negative;  // scale -10: raw 100 is -10, raw -50 is 5
  negative.add_raw(100, -10.0);
  negative.add_raw(RAW_UNKNOWN, -10.0);
  negative.add_raw(-50, -10.0);
  check_close("aggregate: negative scale count", negative.count(), 2);
  check_close("aggregate: negative scale min", negative.min(), -10.0);
  check_close("aggregate: negative scale max", negative.max(), 5.0);
  check_close("aggregate: negative scale average", negative.average(), -2.5);

  std::printf("\n== sidecar_slot_seq ==\n");
  // The CRC-32 values are fixed constants from an independent implementation
  // (zlib) over body[i] = (i * 7 + 3) & 0xFF, so the helper and the host's
  // crc32() stand-in cannot agree on a wrong one.
  const auto make_slot = [](uint8_t *slot, size_t length, uint8_t magic_low, uint8_t seq, uint32_t crc) {
    const uint8_t header[8] = {magic_low, 0x48, 0x53, 0x54, seq, 0, 0, 0};
    for (size_t i = 0; i < 8; i++)
      slot[i] = header[i];
    for (size_t i = 0; i < 4; i++)
      slot[SIDECAR_CRC_OFFSET + i] = static_cast<uint8_t>(crc >> (8 * i));
    for (size_t i = SIDECAR_BODY_OFFSET; i < length; i++)
      slot[i] = static_cast<uint8_t>((i - SIDECAR_BODY_OFFSET) * 7 + 3);
  };
  uint8_t one[SIDECAR1_BYTES];
  uint8_t two[SIDECAR2_BYTES];
  make_slot(one, SIDECAR1_BYTES, 0x31, 41, 676004638u);
  make_slot(two, SIDECAR2_BYTES, 0x32, 7, 3328491254u);
  check_close("sidecar: a valid TSH1 slot", sidecar_slot_seq(one, SIDECAR1_BYTES), 41);
  check_close("sidecar: a valid TSH2 slot", sidecar_slot_seq(two, SIDECAR2_BYTES), 7);
  check_close("sidecar: truncated by one byte", sidecar_slot_seq(two, SIDECAR2_BYTES - 1), 0);
  check_close("sidecar: shorter than the slot header", sidecar_slot_seq(two, SIDECAR_BODY_OFFSET - 1), 0);
  check_close("sidecar: null buffer", sidecar_slot_seq(nullptr, SIDECAR2_BYTES), 0);
  two[SIDECAR2_BYTES - 1] ^= 0x01;
  check_close("sidecar: a corrupted body", sidecar_slot_seq(two, SIDECAR2_BYTES), 0);
  two[SIDECAR2_BYTES - 1] ^= 0x01;
  two[0] = 0x33;
  check_close("sidecar: unknown magic", sidecar_slot_seq(two, SIDECAR2_BYTES), 0);
  two[0] = 0x32;
  two[4] = 0;
  check_close("sidecar: sequence 0 is not a slot", sidecar_slot_seq(two, SIDECAR2_BYTES), 0);

  std::printf("\n== configuration codes shared with __init__.py ==\n");
  check_close("MISSING_SKIP is 0", MISSING_SKIP, 0);
  check_close("MISSING_HOLD is 1", MISSING_HOLD, 1);
  check_close("MISSING_SENTINEL is 2", MISSING_SENTINEL, 2);
  check_close("MEMORY_INTERNAL is 0 (TSDB_ALLOC_INTERNAL_RAM)", MEMORY_INTERNAL, 0);
  check_close("MEMORY_PSRAM is 1 (TSDB_ALLOC_PSRAM)", MEMORY_PSRAM, 1);
  check_close("MEMORY_AUTO is 2 (TSDB_ALLOC_AUTO)", MEMORY_AUTO, 2);
  check_close("RAW_UNKNOWN is the int16 minimum", RAW_UNKNOWN, -32768);
  check_close("RAW_MIN leaves RAW_UNKNOWN free", RAW_MIN, -32767);
  check_close("RAW_MAX is the int16 maximum", RAW_MAX, 32767);
  check_close("INDEX_DEFAULT_STRIDE matches esp_tsdb", INDEX_DEFAULT_STRIDE, 380);
  check_close("MAX_RECORDS_RESERVE matches TSDB_CALC_MAX_RECORDS", MAX_RECORDS_RESERVE, 2048);

  if (failures == 0) {
    std::printf("\nAll tsdb_math tests passed.\n");
    return 0;
  }
  std::printf("\n%d tsdb_math test(s) FAILED.\n", failures);
  return 1;
}
