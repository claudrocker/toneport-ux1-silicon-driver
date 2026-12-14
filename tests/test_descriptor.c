// Unit tests for the descriptor parser and profile validator. No hardware needed.
#include "ux1_descriptor.h"
#include "ux1_profile.h"

#include <stdio.h>
#include <string.h>

#ifndef FIXTURE_DIR
#define FIXTURE_DIR "fixtures"  // the Makefile passes this; tests run from the repo root
#endif

static int failures = 0, checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

// ---------------------------------------------------------------------------
// Synthetic UX1-shaped configuration descriptor (layout from the spec).
// config (9) + 5 x [interface (9) + EP 0x01 (7) + EP 0x82 (7)] = 124 bytes.

#define ALT_SIZE 23
#define ALT_OFF(n) (9 + (n) * ALT_SIZE)
#define EP_OUT_OFF(n) (ALT_OFF(n) + 9)
#define EP_IN_OFF(n) (ALT_OFF(n) + 16)
#define UX1_LEN (9 + 5 * ALT_SIZE)

static const uint16_t out_pkt[5] = {0, 192, 180, 288, 270};
static const uint16_t in_pkt[5] = {0, 200, 188, 300, 282};

static size_t build_ux1(uint8_t *b) {
    uint8_t cfg[9] = {9, 0x02, UX1_LEN & 0xff, UX1_LEN >> 8, 1, 1, 0, 0xa0, 249};
    memcpy(b, cfg, 9);
    for (int n = 0; n < 5; n++) {
        uint8_t itf[9] = {9, 0x04, 0, (uint8_t)n, 2, 0xff, 0, 0, 0};
        uint8_t eo[7] = {7, 0x05, 0x01, 0x01, out_pkt[n] & 0xff, out_pkt[n] >> 8, 1};
        uint8_t ei[7] = {7, 0x05, 0x82, 0x01, in_pkt[n] & 0xff, in_pkt[n] >> 8, 1};
        memcpy(b + ALT_OFF(n), itf, 9);
        memcpy(b + EP_OUT_OFF(n), eo, 7);
        memcpy(b + EP_IN_OFF(n), ei, 7);
    }
    return UX1_LEN;
}

static void set_total(uint8_t *b, size_t total) {
    b[2] = total & 0xff;
    b[3] = (uint8_t)(total >> 8);
}

static int is_zeroed(const ux1_config *c) {
    static const ux1_config zero;
    return memcmp(c, &zero, sizeof zero) == 0;
}

// ---------------------------------------------------------------------------
// 2.1 Parsing a well-formed descriptor

static void test_parse_ux1_shape(void) {
    uint8_t b[256];
    size_t len = build_ux1(b);
    ux1_config c;
    CHECK(ux1_parse_config(b, len, &c) == UX1_OK);
    CHECK(c.total_length == UX1_LEN);
    CHECK(c.declared_interfaces == 1);
    CHECK(c.config_value == 1);
    CHECK(c.max_power == 249);
    CHECK(c.num_interfaces == 1);
    CHECK(c.itf[0].number == 0);
    CHECK(c.itf[0].num_alts == 5);
    for (int n = 0; n < 5; n++) {
        const ux1_altsetting *a = &c.itf[0].alt[n];
        CHECK(a->alt == n);
        CHECK(a->iface_class == 0xff);
        CHECK(a->num_endpoints == 2);
        CHECK(a->ep[0].address == 0x01 && a->ep[0].max_packet == out_pkt[n]);
        CHECK(a->ep[1].address == 0x82 && a->ep[1].max_packet == in_pkt[n]);
        CHECK((a->ep[0].attributes & 3) == 1 && a->ep[1].interval == 1);
    }
}

static void test_skips_unknown_descriptors(void) {
    // Insert a 5-byte class-specific descriptor (type 0x24) after alt 0's interface.
    uint8_t b[256], src[256];
    size_t len = build_ux1(src);
    size_t at = EP_OUT_OFF(0);
    memcpy(b, src, at);
    uint8_t cs[5] = {5, 0x24, 1, 2, 3};
    memcpy(b + at, cs, 5);
    memcpy(b + at + 5, src + at, len - at);
    set_total(b, len + 5);
    ux1_config c;
    CHECK(ux1_parse_config(b, len + 5, &c) == UX1_OK);
    CHECK(c.itf[0].num_alts == 5 && c.itf[0].alt[0].num_endpoints == 2);
}

static void test_ignores_bytes_past_total_length(void) {
    uint8_t b[256];
    size_t len = build_ux1(b);
    memset(b + len, 0xee, 10);  // trailing garbage beyond wTotalLength
    ux1_config c;
    CHECK(ux1_parse_config(b, len + 10, &c) == UX1_OK);
    CHECK(c.itf[0].num_alts == 5);
}

// ---------------------------------------------------------------------------
// 2.2 Malformed input: always an error, never a partial model

static void expect_error(const uint8_t *b, size_t len, ux1_status want, const char *what) {
    ux1_config c;
    memset(&c, 0x5a, sizeof c);  // poison: parser must zero it
    ux1_status got = ux1_parse_config(b, len, &c);
    checks++;
    if (got != want) {
        failures++;
        fprintf(stderr, "FAIL %s: got '%s', want '%s'\n", what, ux1_status_str(got), ux1_status_str(want));
    }
    CHECK(is_zeroed(&c));
}

static void test_malformed(void) {
    uint8_t b[256];
    size_t len;

    len = build_ux1(b);
    expect_error(b, 8, UX1_ERR_SHORT, "buffer shorter than 9 bytes");
    expect_error(NULL, 0, UX1_ERR_SHORT, "NULL buffer");

    len = build_ux1(b);
    expect_error(b, len - 10, UX1_ERR_TOTAL_LENGTH, "wTotalLength larger than buffer");

    // Endpoint cut off midway, with wTotalLength consistent with the buffer.
    len = build_ux1(b);
    size_t cut = EP_IN_OFF(4) + 3;
    set_total(b, cut);
    expect_error(b, cut, UX1_ERR_TRUNCATED, "endpoint descriptor cut off midway");

    // bLength 0 inside the descriptor walk (would loop forever if unguarded).
    len = build_ux1(b);
    b[EP_OUT_OFF(2)] = 0;
    expect_error(b, len, UX1_ERR_BAD_LENGTH, "bLength 0");

    len = build_ux1(b);
    b[1] = 0x04;
    expect_error(b, len, UX1_ERR_BAD_TYPE, "wrong bDescriptorType on configuration");

    // Endpoint descriptor too short for its type.
    len = build_ux1(b);
    b[EP_OUT_OFF(1)] = 6;  // shrink 7 -> 6; following bytes reinterpreted
    expect_error(b, len, UX1_ERR_BAD_LENGTH, "endpoint bLength < 7");

    // Endpoint before any interface.
    len = build_ux1(b);
    uint8_t orphan[256];
    memcpy(orphan, b, 9);
    memcpy(orphan + 9, b + EP_OUT_OFF(0), 7);
    set_total(orphan, 16);
    orphan[4] = 0;
    expect_error(orphan, 16, UX1_ERR_ORPHAN_ENDPOINT, "endpoint outside interface");

    // bNumEndpoints says 2 but only 1 endpoint follows.
    len = build_ux1(b);
    b[ALT_OFF(3) + 4] = 3;
    expect_error(b, len, UX1_ERR_ENDPOINT_COUNT, "bNumEndpoints mismatch");

    // Every prefix of a valid descriptor (with wTotalLength left intact) is rejected.
    len = build_ux1(b);
    for (size_t n = 0; n < len; n++) {
        ux1_config c;
        if (ux1_parse_config(b, n, &c) == UX1_OK) {
            failures++;
            fprintf(stderr, "FAIL prefix of %zu bytes parsed as OK\n", n);
        }
        checks++;
    }
}

// ---------------------------------------------------------------------------
// 3.1 / 3.2 Profile validation

typedef struct {
    const char *field;
    long expected, actual;
} want_mismatch;

// Parses `b`, validates it and checks the mismatch list is exactly `want`.
static void expect_mismatches(const uint8_t *b, size_t len, const want_mismatch *want, int nwant,
                              const char *what) {
    ux1_config c;
    ux1_status s = ux1_parse_config(b, len, &c);
    checks++;
    if (s != UX1_OK) {
        failures++;
        fprintf(stderr, "FAIL %s: parse error '%s'\n", what, ux1_status_str(s));
        return;
    }
    ux1_mismatches mm;
    ux1_mismatches_init(&mm);
    ux1_validate_config(&c, &mm);
    int ok = mm.count == nwant && !mm.overflow;
    for (int i = 0; ok && i < nwant; i++)
        ok = strcmp(mm.m[i].field, want[i].field) == 0 && mm.m[i].expected == want[i].expected &&
             mm.m[i].actual == want[i].actual;
    checks++;
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL %s: got %d mismatches:\n", what, mm.count);
        for (int i = 0; i < mm.count; i++)
            fprintf(stderr, "  %s expected=%ld actual=%ld\n", mm.m[i].field, mm.m[i].expected, mm.m[i].actual);
    }
}

static void test_profile_match(void) {
    uint8_t b[256];
    size_t len = build_ux1(b);
    expect_mismatches(b, len, NULL, 0, "synthetic UX1 matches profile");

    ux1_mismatches mm;
    ux1_mismatches_init(&mm);
    ux1_validate_device(0xff, 1, &mm);
    CHECK(mm.count == 0);
}

static void test_profile_mismatches(void) {
    uint8_t b[256];
    size_t len;

    len = build_ux1(b);
    b[EP_IN_OFF(2) + 4] = 190;  // 188 -> 190
    want_mismatch pkt[] = {{"interface[0].alt[2].ep[0x82].max_packet", 188, 190}};
    expect_mismatches(b, len, pkt, 1, "changed max packet on 0x82 alt 2");

    len = build_ux1(b);
    set_total(b, ALT_OFF(4));  // drop alt 4
    want_mismatch noalt[] = {{"interface[0].num_alts", 5, 4}, {"interface[0].alt[4].present", 1, 0}};
    expect_mismatches(b, ALT_OFF(4), noalt, 2, "missing alt 4");

    // Extra endpoint 0x83 appended to alt 4 (the last alt, so it goes at the end).
    len = build_ux1(b);
    uint8_t extra[7] = {7, 0x05, 0x83, 0x01, 8, 0, 1};
    memcpy(b + len, extra, 7);
    set_total(b, len + 7);
    b[ALT_OFF(4) + 4] = 3;
    want_mismatch ep3[] = {{"interface[0].alt[4].num_endpoints", 2, 3}, {"interface[0].alt[4].ep[0x83].present", 0, 1}};
    expect_mismatches(b, len + 7, ep3, 2, "extra endpoint");

    len = build_ux1(b);
    b[EP_OUT_OFF(3) + 3] = 0x02;  // bulk
    want_mismatch bulk[] = {{"interface[0].alt[3].ep[0x01].transfer_type", 1, 2}};
    expect_mismatches(b, len, bulk, 1, "bulk instead of isochronous");

    len = build_ux1(b);
    b[EP_IN_OFF(1) + 2] = 0x02;  // 0x82 IN -> 0x02 OUT
    want_mismatch dir[] = {{"interface[0].alt[1].ep[0x82].present", 1, 0}, {"interface[0].alt[1].ep[0x02].present", 0, 1}};
    expect_mismatches(b, len, dir, 2, "wrong endpoint direction");

    ux1_mismatches mm;
    ux1_mismatches_init(&mm);
    ux1_validate_device(0x00, 1, &mm);
    CHECK(mm.count == 1 && strcmp(mm.m[0].field, "device.class") == 0 && mm.m[0].expected == 255);
}

// ---------------------------------------------------------------------------
// 6.2 Recorded capture from the physical unit

static void test_recorded_fixture(void) {
    uint8_t b[512];
    FILE *f = fopen(FIXTURE_DIR "/ux1-config-descriptor.bin", "rb");
    CHECK(f != NULL);
    if (f == NULL) return;
    size_t len = fread(b, 1, sizeof b, f);
    fclose(f);
    CHECK(len == UX1_LEN);

    expect_mismatches(b, len, NULL, 0, "recorded fixture matches profile");

    // The real capture is byte-identical to the synthetic descriptor the tests use.
    uint8_t synth[256];
    build_ux1(synth);
    CHECK(len == UX1_LEN && memcmp(b, synth, UX1_LEN) == 0);

    // Truncated at an endpoint boundary (drops alt 4's IN endpoint).
    expect_error(b, EP_IN_OFF(4), UX1_ERR_TOTAL_LENGTH, "fixture truncated at endpoint boundary");
}

int main(void) {
    test_parse_ux1_shape();
    test_skips_unknown_descriptors();
    test_ignores_bytes_past_total_length();
    test_malformed();
    test_profile_match();
    test_profile_mismatches();
    test_recorded_fixture();

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
