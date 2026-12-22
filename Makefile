CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -g
CFLAGS  += -Wall -Wextra -Werror -Isrc
LDFLAGS ?=

# `make test SAN=1` builds everything with AddressSanitizer + UBSan.
ifeq ($(SAN),1)
CFLAGS  += -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined
endif

BUILD := build
CORE  := src/ux1_descriptor.c src/ux1_profile.c
AUDIO := src/ux1_format.c src/ux1_wav.c src/ux1_analysis.c
PLAY  := src/ux1_signal.c src/ux1_latency.c
LOWLAT := src/ux1_frames.c src/ux1_dropout.c src/ux1_monitor.c src/ux1_loopback.c src/ux1_signal.c \
          src/ux1_latency.c src/ux1_analysis.c src/ux1_format.c src/ux1_protocol.c
USB   := src/ux1_protocol.c src/ux1_session.c src/ux1_stream.c
DARWIN_LIBS := -framework IOKit -framework CoreFoundation
LIBUSB_CFLAGS = $(shell pkg-config --cflags libusb-1.0)
LIBUSB_LIBS   = $(shell pkg-config --libs libusb-1.0)

.PHONY: all test clean

all: $(BUILD)/ux1-discover $(BUILD)/ux1-capture $(BUILD)/ux1-play $(BUILD)/ux1-lowlat

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/ux1-discover: tools/ux1-discover.c src/ux1_usb_darwin.c $(CORE) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) tools/ux1-discover.c src/ux1_usb_darwin.c $(CORE) $(LDFLAGS) $(DARWIN_LIBS) -o $@

$(BUILD)/ux1-capture: tools/ux1-capture.c $(USB) $(AUDIO) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) $(LIBUSB_CFLAGS) tools/ux1-capture.c $(USB) $(AUDIO) $(LDFLAGS) $(LIBUSB_LIBS) -o $@

$(BUILD)/ux1-play: tools/ux1-play.c $(USB) $(AUDIO) $(PLAY) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) $(LIBUSB_CFLAGS) tools/ux1-play.c $(USB) $(AUDIO) $(PLAY) $(LDFLAGS) $(LIBUSB_LIBS) -o $@

$(BUILD)/ux1-lowlat: tools/ux1-lowlat.c src/ux1_iokit.c src/ux1_lowlat.c $(LOWLAT) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) tools/ux1-lowlat.c src/ux1_iokit.c src/ux1_lowlat.c $(LOWLAT) $(LDFLAGS) $(DARWIN_LIBS) -o $@

$(BUILD)/test_descriptor: tests/test_descriptor.c $(CORE) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) -DFIXTURE_DIR='"fixtures"' tests/test_descriptor.c $(CORE) $(LDFLAGS) -o $@

$(BUILD)/test_capture: tests/test_capture.c $(AUDIO) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) tests/test_capture.c $(AUDIO) $(LDFLAGS) -lm -o $@

$(BUILD)/test_playback: tests/test_playback.c $(AUDIO) $(PLAY) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) tests/test_playback.c $(AUDIO) $(PLAY) $(LDFLAGS) -lm -o $@

$(BUILD)/test_lowlat: tests/test_lowlat.c $(LOWLAT) src/*.h | $(BUILD)
	$(CC) $(CFLAGS) tests/test_lowlat.c $(LOWLAT) $(LDFLAGS) -lm -o $@

test: $(BUILD)/test_descriptor $(BUILD)/test_capture $(BUILD)/test_playback $(BUILD)/test_lowlat
	./$(BUILD)/test_descriptor
	./$(BUILD)/test_capture
	./$(BUILD)/test_playback
	./$(BUILD)/test_lowlat

clean:
	rm -rf $(BUILD)
