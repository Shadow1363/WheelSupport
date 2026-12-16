PS5_HOST ?= ps5
PS5_PORT ?= 9021

ifdef PS5_PAYLOAD_SDK
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
$(error PS5_PAYLOAD_SDK is not set: build with ../build.sh, or inside the Docker image)
endif

CFLAGS := -Wall -Wextra -Werror -O2 -g

COMMON := probe_common.c probe_common.h

all: wheelprobe-usb.elf wheelprobe-pad.elf padscan.elf hookprobe.elf wheelpad.elf

wheelprobe-usb.elf: wheelprobe_usb.c g29_layout.c g29_layout.h $(COMMON)
	$(CC) $(CFLAGS) -o $@ wheelprobe_usb.c g29_layout.c probe_common.c

wheelprobe-pad.elf: wheelprobe_pad.c $(COMMON)
	$(CC) $(CFLAGS) -o $@ wheelprobe_pad.c probe_common.c -lScePad -lSceUserService

padscan.elf: padscan.c padscan_logic.c padscan_logic.h $(COMMON)
	$(CC) $(CFLAGS) -o $@ padscan.c padscan_logic.c probe_common.c

hookprobe.elf: wheelprobe_usb.c wheel_map.c wheel_map.h g29_layout.h hookprobe.h hookprobe_report.c hookprobe_report.h $(COMMON)
	$(CC) $(CFLAGS) -DHOOKPROBE -o $@ wheelprobe_usb.c wheel_map.c hookprobe_report.c probe_common.c

wheelpad.elf: wheelpad.c wheelpad_map.c wheelpad_map.h wheelpad_ctl.c wheelpad_ctl.h g29_layout.h $(COMMON)
	$(CC) $(CFLAGS) -o $@ wheelpad.c wheelpad_map.c wheelpad_ctl.c probe_common.c -lpthread

release: all
	$(STRIP) --strip-debug wheelprobe-usb.elf wheelprobe-pad.elf padscan.elf hookprobe.elf wheelpad.elf

clean:
	rm -f *.elf

send-usb: wheelprobe-usb.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

send-pad: wheelprobe-pad.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

send-padscan: padscan.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

send-wheelpad: wheelpad.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

.PHONY: all release clean send-wheelpad send-usb send-pad send-padscan
