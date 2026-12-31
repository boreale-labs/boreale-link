# The relay demo, built as another author would build their app: from the client
# folder (client/export.sh), with devkitPro's libnx. `make` gives relay-demo.nro.
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set: install devkitPro's Switch tools)
endif
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := relay-demo
APP_TITLE   := Relay demo
APP_AUTHOR  := boreale-link
APP_VERSION := 1.0.0

# In your own project, copy the folder once and drop this line.
$(shell ../../client/export.sh client >&2)

ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS  := -std=gnu11 -g -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections $(ARCH) \
           -D__SWITCH__ -Iclient -I$(LIBNX)/include
LDFLAGS := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,--gc-sections
LD      := $(CC)
LIBPATHS := -L$(LIBNX)/lib
LIBS    := -lnx
NROFLAGS := --nacp=$(TARGET).nacp

SOURCES := source/main.c $(wildcard client/*.c)
OFILES  := $(SOURCES:%.c=build/%.o)

.PHONY: all clean
all: $(TARGET).nro

build/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OFILES)
$(TARGET).nro: $(TARGET).elf $(TARGET).nacp

clean:
	rm -rf build client $(TARGET).lst $(TARGET).elf $(TARGET).nro $(TARGET).nacp
