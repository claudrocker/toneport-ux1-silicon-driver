// ux1-discover: find TonePort UX1 units and validate them against the expected
// profile. Strictly read-only: see src/ux1_usb_darwin.h.
#include "ux1_descriptor.h"
#include "ux1_profile.h"
#include "ux1_usb_darwin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { EXIT_MATCH = 0, EXIT_ERROR = 1, EXIT_NOT_FOUND = 2, EXIT_MISMATCH = 3 };
typedef enum { RESULT_MATCH, RESULT_MISMATCH, RESULT_ERROR } result_t;

static const char *result_str(result_t r) {
    return r == RESULT_MATCH ? "match" : r == RESULT_MISMATCH ? "mismatch" : "error";
}

typedef struct {
    const ux1_usb_unit *usb;  // NULL in offline (--from-file) mode
    size_t config_len;
    int num_alts;
    result_t result;
    char error[160];
    ux1_mismatches mm;
} report_t;

// Parses and validates one configuration descriptor (plus device fields when online).
static void evaluate(report_t *r, const uint8_t *desc, size_t len) {
    ux1_mismatches_init(&r->mm);
    r->config_len = len;
    if (r->usb != NULL && r->usb->error[0] != '\0') {
        r->result = RESULT_ERROR;
        snprintf(r->error, sizeof r->error, "%s", r->usb->error);
        return;
    }
    ux1_config cfg;
    ux1_status s = ux1_parse_config(desc, len, &cfg);
    if (s != UX1_OK) {
        r->result = RESULT_ERROR;
        snprintf(r->error, sizeof r->error, "malformed configuration descriptor: %s", ux1_status_str(s));
        return;
    }
    for (int i = 0; i < cfg.num_interfaces; i++)
        if (cfg.itf[i].number == 0) r->num_alts = cfg.itf[i].num_alts;
    if (r->usb != NULL) ux1_validate_device(r->usb->device_class, r->usb->num_configurations, &r->mm);
    ux1_validate_config(&cfg, &r->mm);
    r->result = (r->mm.count || r->mm.overflow) ? RESULT_MISMATCH : RESULT_MATCH;
}

// ---------------------------------------------------------------------------
// Output

static void json_str(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static void print_json(const report_t *reps, int n, const char *source, const char *file, int status) {
    printf("{\"source\":");
    json_str(source);
    if (file) {
        printf(",\"file\":");
        json_str(file);
    }
    printf(",\"units\":[");
    for (int i = 0; i < n; i++) {
        const report_t *r = &reps[i];
        printf(i ? ",{" : "{");
        if (r->usb) {
            const ux1_usb_unit *u = r->usb;
            printf("\"vendor\":");
            json_str(u->vendor);
            printf(",\"product\":");
            json_str(u->product);
            printf(",\"vendor_id\":\"0x%04x\",\"product_id\":\"0x%04x\"", UX1_VENDOR_ID, UX1_PRODUCT_ID);
            printf(",\"bcd_device\":\"%x.%02x\",\"device_class\":%u", u->bcd_device >> 8, u->bcd_device & 0xff,
                   u->device_class);
            printf(",\"speed\":");
            json_str(ux1_usb_speed_str(u->speed));
            printf(",\"location_id\":\"0x%08x\",", u->location_id);
        }
        printf("\"config_length\":%zu,\"result\":\"%s\",\"error\":", r->config_len, result_str(r->result));
        if (r->error[0]) json_str(r->error);
        else printf("null");
        printf(",\"mismatches\":[");
        for (int k = 0; k < r->mm.count; k++) {
            printf(k ? ",{\"field\":" : "{\"field\":");
            json_str(r->mm.m[k].field);
            printf(",\"expected\":%ld,\"actual\":%ld}", r->mm.m[k].expected, r->mm.m[k].actual);
        }
        printf("],\"mismatches_truncated\":%s}", r->mm.overflow ? "true" : "false");
    }
    printf("],\"exit_status\":%d}\n", status);
}

static void print_human(const report_t *reps, int n, const char *file) {
    if (n == 0) {
        printf("No TonePort UX1 found (VID 0x%04x, PID 0x%04x).\n", UX1_VENDOR_ID, UX1_PRODUCT_ID);
        return;
    }
    for (int i = 0; i < n; i++) {
        const report_t *r = &reps[i];
        if (r->usb) {
            const ux1_usb_unit *u = r->usb;
            printf("TonePort UX1 #%d\n", i + 1);
            printf("  Identity:  %s / %s, bcdDevice %x.%02x, class %u\n", u->vendor, u->product,
                   u->bcd_device >> 8, u->bcd_device & 0xff, u->device_class);
            printf("  Bus:       %s, location 0x%08x\n", ux1_usb_speed_str(u->speed), u->location_id);
        } else {
            printf("Descriptor file %s\n", file);
        }
        if (r->result != RESULT_ERROR)
            printf("  Config:    %zu bytes, interface 0 with %d alternate settings\n", r->config_len, r->num_alts);
        printf("  Result:    %s\n", result_str(r->result));
        if (r->error[0]) printf("  Error:     %s\n", r->error);
        for (int k = 0; k < r->mm.count; k++)
            printf("    %s: expected %ld, actual %ld\n", r->mm.m[k].field, r->mm.m[k].expected, r->mm.m[k].actual);
        if (r->mm.overflow) printf("    (more mismatches not shown)\n");
    }
}

static int exit_status(const report_t *reps, int n) {
    if (n == 0) return EXIT_NOT_FOUND;
    int status = EXIT_MATCH;
    for (int i = 0; i < n; i++) {
        if (reps[i].result == RESULT_ERROR) return EXIT_ERROR;
        if (reps[i].result == RESULT_MISMATCH) status = EXIT_MISMATCH;
    }
    return status;
}

// ---------------------------------------------------------------------------

static void usage(FILE *f) {
    fprintf(f,
            "usage: ux1-discover [--json] [--save FILE | --from-file FILE]\n"
            "  --json            print one JSON document on stdout\n"
            "  --save FILE       also write the unit's raw configuration descriptor to FILE\n"
            "  --from-file FILE  validate a saved descriptor instead of reading USB\n"
            "  --version         print the version and exit\n"
            "exit status: 0 match, 1 error, 2 not found, 3 mismatch\n");
}

static int read_file(const char *path, uint8_t *buf, size_t cap, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    *len = fread(buf, 1, cap, f);
    int bad = ferror(f) || (!feof(f) && fgetc(f) != EOF);  // error, or file larger than cap
    fclose(f);
    return bad ? -1 : 0;
}

int main(int argc, char **argv) {
    int json = 0;
    const char *save = NULL, *from = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) json = 1;
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) save = argv[++i];
        else if (!strcmp(argv[i], "--from-file") && i + 1 < argc) from = argv[++i];
        else if (!strcmp(argv[i], "--version")) {
            printf("ux1-discover %s\n", UX1_VERSION);
            return EXIT_MATCH;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(stdout);
            return EXIT_MATCH;
        } else {
            usage(stderr);
            return EXIT_ERROR;
        }
    }
    if (save && from) {
        fprintf(stderr, "ux1-discover: --save and --from-file cannot be combined\n");
        return EXIT_ERROR;
    }

    static report_t reps[UX1_USB_MAX_UNITS];
    int n = 0;

    if (from) {
        static uint8_t buf[UX1_USB_MAX_CONFIG_LEN];
        size_t len = 0;
        if (read_file(from, buf, sizeof buf, &len) != 0) {
            fprintf(stderr, "ux1-discover: cannot read %s (missing, unreadable or larger than %zu bytes)\n", from,
                    sizeof buf);
            return EXIT_ERROR;
        }
        n = 1;
        evaluate(&reps[0], buf, len);
    } else {
        static ux1_usb_unit units[UX1_USB_MAX_UNITS];
        char err[160] = "";
        int found = ux1_usb_find_units(units, UX1_USB_MAX_UNITS, err, sizeof err);
        if (found < 0) {
            fprintf(stderr, "ux1-discover: USB enumeration failed: %s\n", err);
            return EXIT_ERROR;
        }
        if (found > UX1_USB_MAX_UNITS)
            fprintf(stderr, "ux1-discover: %d units found, reporting the first %d\n", found, UX1_USB_MAX_UNITS);
        n = found > UX1_USB_MAX_UNITS ? UX1_USB_MAX_UNITS : found;
        for (int i = 0; i < n; i++) {
            reps[i].usb = &units[i];
            evaluate(&reps[i], units[i].config_desc, units[i].config_len);
        }
        if (save) {
            if (n != 1) {
                fprintf(stderr, "ux1-discover: --save needs exactly one unit, found %d\n", found);
                return n == 0 ? EXIT_NOT_FOUND : EXIT_ERROR;
            }
            if (units[0].config_len == 0) {
                fprintf(stderr, "ux1-discover: no descriptor to save: %s\n", units[0].error);
                return EXIT_ERROR;
            }
            FILE *f = fopen(save, "wb");
            if (!f || fwrite(units[0].config_desc, 1, units[0].config_len, f) != units[0].config_len ||
                fclose(f) != 0) {
                fprintf(stderr, "ux1-discover: cannot write %s\n", save);
                return EXIT_ERROR;
            }
            fprintf(stderr, "ux1-discover: wrote %zu bytes to %s\n", units[0].config_len, save);
        }
    }

    int status = exit_status(reps, n);
    if (json) print_json(reps, n, from ? "file" : "usb", from, status);
    else print_human(reps, n, from);
    return status;
}
