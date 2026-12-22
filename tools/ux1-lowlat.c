// ux1-lowlat: low-latency streaming experiments on a TonePort UX1 through
// IOKit, without libusb. It CHANGES device state and always returns the device
// to idle (alt 0, interface released) before exiting.
#include "ux1_analysis.h"
#include "ux1_iokit.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SETTLE_MS 1000  // Linux TONEPORT_PCM_DELAY: 1 s between init and streaming

static volatile sig_atomic_t interrupted = 0;
static void on_sigint(int sig) {
    (void)sig;
    interrupted = 1;
}

static void log_stderr(const char *msg) { fprintf(stderr, "ux1-lowlat: %s\n", msg); }

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    char err[256] = "";
    static ux1_io io;
    ux1_io_status st = ux1_io_open(&io, log_stderr, err, sizeof err);
    if (st != UX1_IO_OK) {
        log_stderr(err);
        return st == UX1_IO_NOT_FOUND ? UX1_EXIT_NOT_FOUND : st == UX1_IO_BUSY ? UX1_EXIT_BUSY : UX1_EXIT_ERROR;
    }
    int status = UX1_EXIT_ERROR;
    if (ux1_io_set_alt(&io, 2, err, sizeof err) != 0) goto out;

    ux1_transport t = ux1_io_transport(&io);
    uint8_t fw, sn[4];
    if (ux1_proto_read_data(&t, 0x80c2, &fw, 1, err, sizeof err) == 0) printf("firmware %u\n", fw);
    else log_stderr(err);
    if (ux1_proto_read_data(&t, 0x80d0, sn, 4, err, sizeof err) == 0)
        printf("serial %u\n", sn[0] | sn[1] << 8 | sn[2] << 16 | (uint32_t)sn[3] << 24);
    else log_stderr(err);

    if (ux1_proto_init(&t, UX1_INPUT_INSTRUMENT, (uint32_t)time(NULL), err, sizeof err) != 0) goto out;
    for (int i = 0; i < SETTLE_MS / 10 && !interrupted; i++) usleep(10000);
    status = UX1_EXIT_OK;
out:
    ux1_io_close(&io);
    if (status != UX1_EXIT_OK) log_stderr(err);
    return status;
}
