# NotaTV shell
PKG_CONFIG ?= pkg-config
CC ?= cc
CFLAGS ?= -O2 -g
override CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation
override CFLAGS += $(shell $(PKG_CONFIG) --cflags sdl3 libcurl libdrm egl glesv2 gbm dbus-1 libupnp mpv)
# Twitch app (dev.twitch.tv): the Client ID is read from the private file ../../secrets/twitch-client-id (not in git)
SECRETS ?= $(CURDIR)/../../secrets
TW_ID := $(shell cat $(SECRETS)/twitch-client-id 2>/dev/null)
override CFLAGS += -DTW_CLIENT_ID=\"$(TW_ID)\"
# version shown on the home screen etc.: from the VERSION file in the repo root
VERSION_FILE ?= $(CURDIR)/../../VERSION
TV_VER := $(shell cat $(VERSION_FILE) 2>/dev/null)
override CFLAGS += -DTV_VERSION=\"$(if $(TV_VER),$(TV_VER),dev)\"
LIBS = $(shell $(PKG_CONFIG) --libs sdl3 libcurl libdrm egl glesv2 gbm dbus-1 libupnp mpv) -lz -lm -lpthread

SRCS = main.c i18n.c drm_util.c kms_present.c subs.c gfx.c input.c util.c player.c widgets.c ui_home.c again.c vview.c \
       ui_net.c bt.c dlna.c mirror.c moon.c ui_settings.c netdisc.c apps.c ui_appstore.c appcat.c update_notice.c usage_ping.c phone_state.c report.c tz.c ui_setup.c quick.c screensaver.c stats.c ui_stats.c notify.c power_warn.c stb_impl.c vendor/cJSON.c vendor/qrcodegen.c vendor/tweetnacl.c
OBJS = $(SRCS:.c=.o)

all: tvshell notasplash mediarun cecd phonebox

tvshell: $(OBJS)
	$(CC) $(LDFLAGS) -rdynamic -o $@ $(OBJS) $(LIBS) -ldl

%.o: %.c $(wildcard *.h)
	$(CC) $(CFLAGS) -c -o $@ $<

stb_impl.o: override CFLAGS += -Wno-unused-function -Wno-sign-compare
vendor/cJSON.o vendor/qrcodegen.o vendor/tweetnacl.o: override CFLAGS += -Wno-all -Wno-extra

# boot animation (only libdrm; see splash.c)
notasplash: splash.c vendor/stb_truetype.h
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-sign-compare $(LDFLAGS) -o $@ splash.c $(shell $(PKG_CONFIG) --libs libdrm) -lm

# starts mpv/ffprobe/yt-dlp/UxPlay, as the user "media" when media_user=1 (see mediarun.c)
mediarun: mediarun.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ mediarun.c

# answers the HDMI-CEC questions the kernel does not (Samsung Anynet+ needs them), see cecd.c
cecd: cecd.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ cecd.c

# opens what the phone page sends encrypted (S6), see phonebox.c; tweetnacl is public domain
phonebox: phonebox.c vendor/tweetnacl.c vendor/tweetnacl.h
	$(CC) $(CFLAGS) -Wno-sign-compare -Wno-unused-parameter -Wno-unterminated-string-initialization $(LDFLAGS) -o $@ phonebox.c vendor/tweetnacl.c

clean:
	rm -f tvshell notasplash mediarun cecd phonebox $(OBJS)

.PHONY: all clean
