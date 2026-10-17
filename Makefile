# PF1007 first-boot UI.
CC ?= gcc
CFLAGS_COMMON := -std=c11 -Wall -Wextra -Wno-unused-parameter -I. -Iui -Iplatform -Ibackend -Iconfig -Iinput
CFLAGS_TEST := $(CFLAGS_COMMON) -O2
CFLAGS_LV := $(CFLAGS_COMMON) -O2 -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE -Ithird_party/lvgl

LVGL_SRCS := $(shell find third_party/lvgl/src -name '*.c' \
	! -path '*/drivers/*' \
	! -path '*/libs/*' \
	! -path '*/draw/nxp/*' \
	! -path '*/draw/vg_lite/*' \
	! -path '*/draw/sdl/*' \
	! -path '*/draw/eve/*' \
	! -path '*/draw/dma2d/*' \
	! -path '*/draw/nema_gfx/*' \
	! -path '*/draw/opengles/*' \
	! -path '*/draw/nanovg/*' \
	! -path '*/draw/espressif/*' \
	! -path '*/draw/sifli/*' \
	! -path '*/draw/snapshot/*' \
	! -path '*/draw/renesas/*' \
	! -path '*/font/freetype/*' \
	! -path '*/font/tiny_ttf/*' \
	! -path '*/font/binfont_loader/*' \
	! -path '*/font/font_manager/*' \
	! -path '*/font/imgfont/*' \
	! -name 'lv_font_montserrat_*' \
	! -name 'lv_font_dejavu_*' \
	! -name 'lv_font_unscii_*' \
	! -name 'lv_font_source_han_*' \
	! -path '*/debugging/*' \
	! -path '*/others/*' | sort)

FONT_SRCS := $(wildcard ui/fonts/*.c)
UI_SRCS := ui/fonts.c ui/layout_gen.c ui/icons_gen.c ui/theme.c ui/render.c ui/kit.c
APP_SRCS := ui/app.c backend/backend_fake.c backend/store.c config/config.c

TEST_SRCS := tests/test_main.c config/config.c input/input.c backend/backend_fake.c backend/store.c
SCREEN_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) platform/pngwrite.c platform/headless.c
SIM_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/sim_sdl.c \
	$(wildcard third_party/lvgl/src/drivers/sdl/*.c)
FRAME_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) input/input.c \
	platform/fbdev_main.c \
	third_party/lvgl/src/drivers/display/fb/lv_linux_fbdev.c \
	third_party/lvgl/src/drivers/evdev/lv_evdev.c

TEST_OBJS := $(patsubst %.c,out/obj/test/%.o,$(TEST_SRCS))
SCREEN_OBJS := $(patsubst %.c,out/obj/screen/%.o,$(SCREEN_SRCS))
SIM_OBJS := $(patsubst %.c,out/obj/sim/%.o,$(SIM_SRCS))
FRAME_OBJS := $(patsubst %.c,out/obj/frame/%.o,$(FRAME_SRCS))

.PHONY: all test screenshots diff sim sim-build sim-native sim-docker sim-inner frame frame-inner fonts

all: test

fonts:
	./tools/fonts.sh

test: out/bin/pf1007-test out/obj/stub/backend_stub.o
	./out/bin/pf1007-test

out/bin/pf1007-test: $(TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(TEST_OBJS)

out/obj/test/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -c $< -o $@

out/obj/stub/backend_stub.o: backend/backend_stub.c backend/store.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -c backend/backend_stub.c -o $@

screenshots: out/bin/pf1007-screens
	@mkdir -p out/screens/1280x800 out/screens/800x1280
	./out/bin/pf1007-screens

out/bin/pf1007-screens: $(SCREEN_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(SCREEN_OBJS) -lm

out/obj/screen/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -c $< -o $@

diff: tools/visual_diff.py
	python3 tools/visual_diff.py

sim-build:
	@if pkg-config --exists sdl2; then $(MAKE) sim-native; else $(MAKE) sim-docker; fi

sim-native: out/bin/pf1007-sim

out/bin/pf1007-sim: $(SIM_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(SIM_OBJS) -lm $(shell pkg-config --libs sdl2)

out/obj/sim/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_TARGET_SIM $(shell pkg-config --cflags sdl2) -c $< -o $@

sim-docker:
	docker build -t pf1007-sim:latest -f docker/sim.Dockerfile docker
	docker run --rm -u $$(id -u):$$(id -g) -v $$PWD:/src -w /src pf1007-sim:latest $(MAKE) sim-inner

sim-inner:
	$(MAKE) -j$$(nproc) sim-native CC=gcc

sim: sim-build
	@if pkg-config --exists sdl2; then ./out/bin/pf1007-sim; \
	else docker run --rm -u $$(id -u):$$(id -g) -e DISPLAY -v /tmp/.X11-unix:/tmp/.X11-unix -v $$PWD:/src -w /src pf1007-sim:latest ./out/bin/pf1007-sim; fi

frame:
	@mkdir -p out/frame out/obj/frame
	docker run --rm -u $$(id -u):$$(id -g) -v $$PWD:/src -w /src pf1007-build:latest \
		$(MAKE) -j$$(nproc) frame-inner CC=arm-linux-gnueabihf-gcc
	sha256sum out/frame/pf1007-ui

frame-inner: out/frame/pf1007-ui

out/frame/pf1007-ui: $(FRAME_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -static -o $@ $(FRAME_OBJS) -lm

out/obj/frame/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_TARGET_FRAME -Os -c $< -o $@
