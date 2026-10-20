# PF1007 first-boot UI.
CC ?= gcc
JPEG_PREFIX ?= out/libjpeg/native
JPEG_INC := -I$(JPEG_PREFIX)/include
JPEG_LIB := $(JPEG_PREFIX)/lib/libjpeg.a
NATIVE_JPEG := out/libjpeg/native/lib/libjpeg.a

PF_BUILD_SHA ?= $(shell git -C $(CURDIR) rev-parse HEAD 2>/dev/null || echo unknown)
CFLAGS_COMMON := -std=c11 -Wall -Wextra -Wno-unused-parameter -I. -Iui -Iplatform -Ibackend -Iconfig -Iinput -Iphoto
CFLAGS_TEST := $(CFLAGS_COMMON) -O2 $(JPEG_INC) -pthread -DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\"
CFLAGS_LV := $(CFLAGS_COMMON) -O2 -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE -Ithird_party/lvgl $(JPEG_INC) -pthread -DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\"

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
UI_SRCS := ui/fonts.c ui/layout_gen.c ui/icons_gen.c ui/theme.c ui/render.c ui/kit.c \
	ui/kbd.c ui/screen_names.c ui/shot.c ui/type.c ui/room_chip.c ui/specbits.c
APP_SRCS := ui/app.c ui/interval_steps.c backend/backend_fake.c backend/share_secret.c \
	backend/share_link.c backend/source_flow.c backend/store.c config/config.c \
	backend/wifi_sched.c platform/boot.c platform/light.c
# Frame talks to wpa_supplicant. Screenshots, sim, asan, and tests keep the fake.
# share_secret.c is the fake's writer. The frame stubs do not link it.
FRAME_APP_SRCS := $(filter-out backend/backend_fake.c backend/share_secret.c,$(APP_SRCS)) \
	backend/wpa_ctrl.c backend/wifi_wpa.c backend/network.c

PHOTO_SRCS := photo/exif.c photo/decoder_jpeg.c photo/decoder_pipe.c photo/prescale.c \
	photo/panel.c photo/worker.c photo/slide.c photo/catalog.c photo/show.c
TEST_SRCS := tests/test_main.c tests/test_task2.c tests/test_task3.c tests/test_follow.c \
	tests/test_task4.c tests/test_source.c config/config.c input/input.c input/mt.c \
	backend/backend_fake.c backend/share_secret.c backend/share_link.c backend/source_flow.c \
	backend/store.c backend/wifi_sched.c platform/backlight.c platform/boot.c platform/light.c \
	ui/kbd.c ui/screen_names.c ui/specbits.c $(PHOTO_SRCS) platform/trace.c \
	platform/rotate270.c platform/ready.c platform/supervise.c platform/frame_wait.c \
	ui/interval_steps.c \
	backend/wpa_ctrl.c backend/network.c tests/test_wpa.c
SCREEN_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/pngwrite.c \
	platform/headless.c platform/backlight.c platform/fb_present.c tests/test_present.c \
	input/input.c input/mt.c $(PHOTO_SRCS) \
	out/gen/standin_10.c platform/trace.c platform/rotate270.c
SIM_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/sim_sdl.c \
	platform/backlight.c input/input.c input/mt.c $(PHOTO_SRCS) out/gen/placeholders.c \
	out/gen/standin_10.c platform/trace.c platform/rotate270.c \
	$(wildcard third_party/lvgl/src/drivers/sdl/*.c)
FRAME_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(FRAME_APP_SRCS) input/input.c input/mt.c \
	platform/backlight.c platform/fb_present.c platform/fbdev_main.c platform/touch_svc.c \
	platform/ready.c platform/supervise.c platform/frame_wait.c \
	$(PHOTO_SRCS) out/gen/placeholders.c \
	out/gen/standin_10.c \
	third_party/lvgl/src/drivers/display/fb/lv_linux_fbdev.c \
	third_party/lvgl/src/drivers/evdev/lv_evdev.c \
	platform/trace.c platform/rotate270.c
ASAN_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/backlight.c \
	platform/touch_svc.c input/input.c input/mt.c $(PHOTO_SRCS) \
	out/gen/placeholders.c out/gen/standin_10.c tests/test_touch_asan.c \
	platform/trace.c platform/rotate270.c

DESIGN_DIR ?= $(HOME)/pf1007/design/first-boot-v6.8-full

TEST_OBJS := $(patsubst %.c,out/obj/test/%.o,$(TEST_SRCS))
SCREEN_OBJS := $(patsubst %.c,out/obj/screen/%.o,$(SCREEN_SRCS))
SIM_OBJS := $(patsubst %.c,out/obj/sim/%.o,$(SIM_SRCS))
FRAME_OBJS := $(patsubst %.c,out/obj/frame/%.o,$(FRAME_SRCS))
ASAN_OBJS := $(patsubst %.c,out/obj/asan/%.o,$(ASAN_SRCS))
FRAME_HOST_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(FRAME_APP_SRCS) \
	platform/backlight.c input/input.c input/mt.c $(PHOTO_SRCS) \
	platform/trace.c platform/rotate270.c out/gen/standin_10.c tests/test_frame_host.c
FRAME_HOST_OBJS := $(patsubst %.c,out/obj/framehost/%.o,$(FRAME_HOST_SRCS))
ASAN_UNIT_OBJS := $(patsubst %.c,out/obj/asan-unit/%.o,$(TEST_SRCS))
TSAN_OBJS := $(patsubst %.c,out/obj/tsan/%.o,$(TEST_SRCS))

SOURCE_DATE_EPOCH := $(shell git -C $(CURDIR) log -1 --format=%ct 2>/dev/null || echo 0)
REPRO_CFLAGS := -ffile-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=.
REPRO_LDFLAGS := -Wl,--build-id=none

.PHONY: all test screenshots screens diff sim sim-build sim-native sim-docker sim-inner frame frame-inner fonts asan-test jpeg-neon-check

all: test

fonts:
	./tools/fonts.sh

$(NATIVE_JPEG):
	./tools/build_jpeg.sh native

test: out/test-photos/wide.jpg out/bin/pf1007-test out/bin/pf1007-asan-unit out/bin/pf1007-tsan \
		out/bin/pf1007-frame-host out/bin/pf1007-screens out/bin/pf1007-asan \
		out/fit-photos/A.land.rgb out/obj/stub/backend_stub.o
	./out/bin/pf1007-test
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan-unit
	TSAN_OPTIONS=halt_on_error=1 \
		./out/bin/pf1007-tsan
	./out/bin/pf1007-frame-host
	DESIGN_DIR="$(DESIGN_DIR)" ./out/bin/pf1007-screens --match
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=0 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan

asan-test: out/bin/pf1007-asan out/test-photos/wide.jpg
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=0 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan

out/bin/pf1007-asan: $(ASAN_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=address,undefined -o $@ $(ASAN_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/asan/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-asan-unit: $(ASAN_UNIT_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=address,undefined -o $@ $(ASAN_UNIT_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/asan-unit/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-tsan: $(TSAN_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=thread -o $@ $(TSAN_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/tsan/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-frame-host: $(FRAME_HOST_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(FRAME_HOST_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/framehost/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS -MMD -MP -c $< -o $@

out/bin/pf1007-jpeg-pixels: tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c $(NATIVE_JPEG) -lm

jpeg-neon-check: out/bin/pf1007-jpeg-pixels out/test-photos/wide.jpg
	./tools/jpeg_neon_check.sh

out/test-photos/wide.jpg: tools/gen_test_photos.py
	python3 tools/gen_test_photos.py out/test-photos

out/bin/pf1007-test: $(TEST_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(TEST_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/test/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -MMD -MP -c $< -o $@

out/obj/stub/backend_stub.o: backend/backend_stub.c backend/store.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -MMD -MP -c backend/backend_stub.c -o $@

screenshots: out/bin/pf1007-screens out/fit-photos/A.land.rgb
	@mkdir -p out/screens/1280x800 out/screens/800x1280 out/screens-day/1280x800 out/screens-day/800x1280
	DESIGN_DIR="$(DESIGN_DIR)" ./out/bin/pf1007-screens

screens: screenshots

# Lossless fitted PNGs for screenshots. Not the JPEG pre-scale path.
out/fit-photos/A.land.rgb: tools/fit_photos.py \
		$(wildcard $(DESIGN_DIR)/placeholders/fit/photo-*.png)
	DESIGN_DIR="$(DESIGN_DIR)" python3 tools/fit_photos.py

# Frame and simulator --screen only. Screenshots do not build these JPEGs.
out/screen-photos/A.land.jpg: tools/prep_screen_photos.py out/bin/pf1007-prescale \
		$(wildcard $(DESIGN_DIR)/placeholders/photo-*.png)
	DESIGN_DIR="$(DESIGN_DIR)" python3 tools/prep_screen_photos.py

out/gen/placeholders.c: tools/embed_placeholders.py out/screen-photos/A.land.jpg
	python3 tools/embed_placeholders.py

out/gen/standin_10.c: tools/embed_standin.py tests/assets/stand-in-10-1280x800.png \
		tests/assets/stand-in-10-800x500.png
	python3 tools/embed_standin.py

out/bin/pf1007-prescale: photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c $(NATIVE_JPEG) -lm

out/bin/pf1007-screens: $(SCREEN_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(SCREEN_OBJS) $(NATIVE_JPEG) -lm -pthread

out/obj/screen/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS -MMD -MP -c $< -o $@

diff: tools/visual_diff.py
	DESIGN_DIR="$(DESIGN_DIR)" python3 tools/visual_diff.py

sim-build:
	@if pkg-config --exists sdl2; then $(MAKE) sim-native; else $(MAKE) sim-docker; fi

sim-native: out/bin/pf1007-sim

out/bin/pf1007-sim: $(SIM_OBJS) $(JPEG_LIB)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(SIM_OBJS) $(JPEG_LIB) -lm -pthread $(shell pkg-config --libs sdl2)

out/obj/sim/%.o: %.c | $(JPEG_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_TARGET_SIM $(shell pkg-config --cflags sdl2) -MMD -MP -c $< -o $@

sim-docker: out/gen/placeholders.c out/gen/standin_10.c
	docker build -t pf1007-sim:latest -f docker/sim.Dockerfile docker
	docker run --rm -u $$(id -u):$$(id -g) -v $$PWD:/src -w /src pf1007-sim:latest \
		sh -c './tools/build_jpeg.sh sim && make -j$$(nproc) sim-inner JPEG_PREFIX=out/libjpeg/sim'

sim-inner:
	$(MAKE) -j$$(nproc) sim-native CC=gcc

sim: sim-build
	@if pkg-config --exists sdl2; then ./out/bin/pf1007-sim; \
	else docker run --rm -u $$(id -u):$$(id -g) -e DISPLAY -v /tmp/.X11-unix:/tmp/.X11-unix -v $$PWD:/src -w /src pf1007-sim:latest ./out/bin/pf1007-sim; fi

frame: out/gen/placeholders.c out/gen/standin_10.c
	@mkdir -p out/frame out/obj/frame
	docker build -t pf1007-frame-build:latest -f docker/frame.Dockerfile docker
	docker run --rm -u $$(id -u):$$(id -g) -e SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-e PF_BUILD_SHA=$(PF_BUILD_SHA) \
		-v $$PWD:/src -w /src pf1007-frame-build:latest \
		sh -c './tools/build_jpeg.sh armhf && make -j$$(nproc) frame-inner CC=arm-linux-gnueabihf-gcc JPEG_PREFIX=out/libjpeg/armhf'
	sha256sum out/frame/pf1007-ui
	mkdir -p out/frame/share/doc/pf1007/fonts
	cp -f third_party/fonts/OFL-Literata.txt third_party/fonts/OFL-SourceSans3.txt \
		out/frame/share/doc/pf1007/fonts/
	@echo "OFL sha check"
	@ok=1; \
	for f in OFL-Literata.txt OFL-SourceSans3.txt; do \
	  got=$$(sha256sum "out/frame/share/doc/pf1007/fonts/$$f" | awk '{print $$1}'); \
	  want=$$(awk -v n="third_party/fonts/$$f" '$$0 == n {getline; if ($$1 == "sha256") {print $$2; exit}}' third_party/LOCK); \
	  if [ -z "$$want" ] || [ "$$got" != "$$want" ]; then \
	    echo "OFL sha mismatch $$f"; echo "got  $$got"; echo "want $$want"; \
	    ok=0; \
	  fi; \
	done; \
	test "$$ok" = 1
	@echo "OFL sha check ok"
	mkdir -p out/frame/share/pf1007/defaults
	cp -f assets/defaults/*.land.jpg assets/defaults/*.port.jpg assets/defaults/*.json \
		out/frame/share/pf1007/defaults/
	@echo "OFL install path: /usr/share/doc/pf1007/fonts/"
	@echo "defaults install path: /usr/share/pf1007/defaults/"

frame-inner: out/frame/pf1007-ui

out/frame/pf1007-ui: $(FRAME_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_LDFLAGS) -o $@ $(FRAME_OBJS) $(JPEG_LIB) -lm -pthread

out/obj/frame/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) -DPF_TARGET_FRAME -Os -MMD -MP -c $< -o $@

out/obj/frame/platform/ready.o: platform/ready.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) -DPF_TARGET_FRAME -Os \
		-DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" -MMD -MP -c $< -o $@

out/obj/test/platform/ready.o: platform/ready.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" -MMD -MP -c $< -o $@

-include $(TEST_OBJS:.o=.d) $(SCREEN_OBJS:.o=.d) $(SIM_OBJS:.o=.d) $(FRAME_OBJS:.o=.d) $(ASAN_OBJS:.o=.d) \
	$(FRAME_HOST_OBJS:.o=.d) $(ASAN_UNIT_OBJS:.o=.d) $(TSAN_OBJS:.o=.d) out/obj/stub/backend_stub.d
