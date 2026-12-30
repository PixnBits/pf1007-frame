# PF1007 first-boot UI.
CC ?= gcc
JPEG_PREFIX ?= out/libjpeg/native
JPEG_INC := -I$(JPEG_PREFIX)/include
JPEG_LIB := $(JPEG_PREFIX)/lib/libjpeg.a
NATIVE_JPEG := out/libjpeg/native/lib/libjpeg.a

PF_BUILD_SHA ?= $(shell git -C $(CURDIR) rev-parse HEAD 2>/dev/null || echo unknown)
CFLAGS_COMMON := -std=c11 -Wall -Wextra -Wno-unused-parameter -I. -Iui -Iplatform -Ibackend -Iconfig -Iinput -Iphoto
# Recursive so SOURCE_DATE_EPOCH, set below, is expanded at use.
# PF_TIMESET_TEST is the host helper only. The frame helper rule does not use this.
CFLAGS_TEST = $(CFLAGS_COMMON) -O2 $(JPEG_INC) -pthread \
	-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) -DPF_TIMESET_TEST -DPF_SOURCE_LIVE \
	-DPF_TEST -DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" \
	-DMBEDTLS_CONFIG_FILE=\"$(CURDIR)/tests/pf_mbedtls_srv_config.h\" \
	-I$(CURDIR)/out/mbedtls/testsrv/include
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
	ui/kbd.c ui/screen_names.c ui/shot.c ui/type.c ui/room_chip.c ui/specbits.c ui/zone.c \
	ui/sun.c ui/tz_places.c
APP_SRCS := ui/app.c ui/update_ui.c ui/interval_steps.c ui/clock_fmt.c backend/backend_fake.c backend/share_secret.c \
	backend/share_link.c backend/source_flow.c backend/store.c backend/source_photos.c backend/status.c \
	config/config.c backend/wifi_saved.c \
	backend/wifi_sched.c platform/boot.c platform/light.c platform/accel.c \
	platform/priv.c platform/reset.c
# Frame talks to wpa_supplicant and the share-link fetcher. Screenshots and
# sim keep the fake. Tests keep the fake unless be_source_test_use_live is on.
FRAME_APP_SRCS := $(filter-out backend/backend_fake.c,$(APP_SRCS)) \
	backend/wpa_ctrl.c backend/wifi_wpa.c backend/network.c backend/source_live.c

PHOTO_SRCS := photo/exif.c photo/decoder_jpeg.c photo/decoder_pipe.c photo/prescale.c \
	photo/prescale_run.c photo/panel.c photo/worker.c photo/slide.c photo/catalog.c photo/show.c
NET_SRCS := src/net/log.c src/net/clock.c src/net/udp_ephemeral.c src/net/dns.c \
	src/net/netup.c src/net/sntp.c src/net/timesync.c src/net/tls.c src/net/http.c src/net/ca.c src/net/timepol.c \
	src/net/netjob.c \
	src/sources/synology.c src/sources/png_jpeg.c
UPDATE_CORE_SRCS := src/update/manifest.c src/update/pubkey.c src/update/sched.c src/update/state.c \
	src/update/fetch.c src/update/service.c
NET_SRCS += $(UPDATE_CORE_SRCS)
# Root-side slot writer sources. Never linked into pf1007-ui (the priv-syscall scan covers src/).
UPDATE_ROOT_SRCS := tools/update/envops.c tools/update/apply.c
TEST_SRCS := tests/test_main.c tests/test_task2.c tests/test_task3.c tests/test_follow.c \
	tests/test_task4.c tests/test_task5.c tests/test_sun.c tests/test_net.c tests/test_update.c \
	tests/test_update_svc.c tests/test_apply.c tests/test_sec.c tests/test_status.c \
	tests/mock_net.c $(UPDATE_ROOT_SRCS) \
	tests/fuzz_dns.c tests/fuzz_json.c tests/fuzz_url.c tests/fuzz_wpa.c tests/test_source.c \
	tests/test_wpa.c config/config.c input/input.c input/mt.c \
	backend/backend_fake.c backend/share_secret.c backend/share_link.c backend/source_flow.c \
	backend/store.c backend/source_photos.c backend/wifi_sched.c backend/wifi_saved.c backend/wpa_ctrl.c backend/network.c \
	backend/source_live.c backend/status.c \
	platform/backlight.c platform/boot.c platform/light.c platform/accel.c platform/ready.c \
	platform/supervise.c platform/single.c platform/priv.c platform/reset.c platform/frame_wait.c \
	ui/kbd.c ui/screen_names.c ui/specbits.c ui/zone.c ui/sun.c ui/tz_places.c $(PHOTO_SRCS) \
	platform/trace.c platform/rotate270.c ui/interval_steps.c ui/clock_fmt.c $(NET_SRCS) \
	tests/tmp_sweep.c tests/fake_wpa.c tests/test_fake_wpa.c \
	tests/flow_parse.c tests/test_flow_parse.c tests/test_dev_hook.c \
	tests/test_single.c tests/test_accel.c tests/test_source_photos.c \
	tests/test_update_ui.c ui/update_ui.c
SCREEN_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/pngwrite.c \
	platform/headless.c platform/backlight.c platform/fb_present.c tests/test_present.c \
	tests/test_remove_ui.c \
	input/input.c input/mt.c $(PHOTO_SRCS) \
	out/gen/standin_10.c platform/trace.c platform/rotate270.c tests/tmp_sweep.c
SIM_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/sim_sdl.c \
	platform/backlight.c input/input.c input/mt.c $(PHOTO_SRCS) out/gen/placeholders.c \
	out/gen/standin_10.c platform/trace.c platform/rotate270.c \
	platform/dev_hook.c platform/dev_input.c platform/dev_hook_ui.c \
	$(wildcard third_party/lvgl/src/drivers/sdl/*.c)
FRAME_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(FRAME_APP_SRCS) input/input.c input/mt.c \
	platform/backlight.c platform/fb_present.c platform/fbdev_main.c platform/touch_svc.c \
	platform/ready.c platform/supervise.c platform/single.c platform/frame_wait.c \
	$(PHOTO_SRCS) out/gen/placeholders.c \
	out/gen/standin_10.c \
	third_party/lvgl/src/drivers/display/fb/lv_linux_fbdev.c \
	third_party/lvgl/src/drivers/evdev/lv_evdev.c \
	platform/trace.c platform/rotate270.c $(NET_SRCS)
# Real fb/touch/wpa UI plus the dev hook. Not in FRAME_SRCS, the image, or the manifest.
FRAME_DEV_SRCS := $(FRAME_SRCS) platform/dev_hook.c platform/dev_input.c platform/dev_hook_ui.c
ASAN_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(APP_SRCS) platform/backlight.c \
	platform/touch_svc.c platform/fb_present.c platform/ready.c platform/supervise.c \
	input/input.c input/mt.c $(PHOTO_SRCS) \
	out/gen/placeholders.c out/gen/standin_10.c tests/test_touch_asan.c \
	tests/test_remove_ui.c \
	platform/trace.c platform/rotate270.c $(NET_SRCS) \
	tests/test_net.c tests/test_update.c tests/test_update_svc.c tests/test_apply.c $(UPDATE_ROOT_SRCS) \
	tests/test_sec.c tests/test_live_text.c tests/mock_net.c \
	tests/fuzz_dns.c tests/fuzz_json.c tests/fuzz_url.c tests/fuzz_wpa.c \
	backend/wpa_ctrl.c backend/network.c \
	backend/source_live.c tests/tmp_sweep.c tests/test_source_photos.c

DESIGN_DIR ?= $(HOME)/pf1007/design/first-boot-v6.8-full

TEST_OBJS := $(patsubst %.c,out/obj/test/%.o,$(TEST_SRCS))
SCREEN_OBJS := $(patsubst %.c,out/obj/screen/%.o,$(SCREEN_SRCS))
SIM_OBJS := $(patsubst %.c,out/obj/sim/%.o,$(SIM_SRCS))
FRAME_OBJS := $(patsubst %.c,out/obj/frame/%.o,$(FRAME_SRCS))
FRAME_DEV_OBJS := $(patsubst %.c,out/frame-dev/obj/%.o,$(FRAME_DEV_SRCS))
ASAN_OBJS := $(patsubst %.c,out/obj/asan/%.o,$(ASAN_SRCS))
FRAME_HOST_SRCS := $(LVGL_SRCS) $(FONT_SRCS) $(UI_SRCS) $(FRAME_APP_SRCS) \
	platform/backlight.c input/input.c input/mt.c $(PHOTO_SRCS) \
	platform/trace.c platform/rotate270.c out/gen/standin_10.c tests/test_frame_host.c \
	$(NET_SRCS)
FRAME_HOST_OBJS := $(patsubst %.c,out/obj/framehost/%.o,$(FRAME_HOST_SRCS))
ASAN_UNIT_OBJS := $(patsubst %.c,out/obj/asan-unit/%.o,$(TEST_SRCS))
TSAN_OBJS := $(patsubst %.c,out/obj/tsan/%.o,$(TEST_SRCS))

# A value already in the environment or on the command line wins. Two
# directory copies with no .git still match when the caller passes the
# commit time. An unset value is that commit time, or 0 when git is absent.
ifndef SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH := $(shell git -C $(CURDIR) log -1 --format=%ct 2>/dev/null || echo 0)
endif
export SOURCE_DATE_EPOCH
# Replaced only when the value changes, so an unchanged epoch does not relink.
# Not installed and not packed into an image.
SDE_STAMP := out/.source-date-epoch
.PHONY: sde-stamp-force
sde-stamp-force:
	@:
$(SDE_STAMP): sde-stamp-force
	@mkdir -p $(dir $@)
	@printf '%s\n' '$(SOURCE_DATE_EPOCH)' > $@.tmp
	@chmod 644 $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi
MBEDTLS_TESTSRV := out/mbedtls/testsrv/lib/libmbedtls.a
MBEDTLS_TESTSRV_LIBS := out/mbedtls/testsrv/lib/libmbedtls.a \
	out/mbedtls/testsrv/lib/libmbedx509.a out/mbedtls/testsrv/lib/libmbedcrypto.a
MBEDTLS_ARM := out/mbedtls/armhf/lib/libmbedtls.a
MBEDTLS_ARM_LIBS := out/mbedtls/armhf/lib/libmbedtls.a \
	out/mbedtls/armhf/lib/libmbedx509.a out/mbedtls/armhf/lib/libmbedcrypto.a
# No -DNDEBUG. Bounds checks in ui/type.c must stay compiled in.
# Repro is the prefix maps, -frandom-seed, and --build-id=none.
REPRO_CFLAGS := -ffile-prefix-map=$(CURDIR)=. -fdebug-prefix-map=$(CURDIR)=. -fno-record-gcc-switches \
	-frandom-seed=pf1007
REPRO_LDFLAGS := -Wl,--build-id=none
FWTOOL_SRCS := tools/fw/fwtool.c tools/fw/fwutil.c tools/fw/mbr.c tools/fw/fat.c \
	tools/fw/script_bin.c tools/fw/extract_gsl.c tools/fw/ext4.c tools/fw/ext4map.c \
	tools/fw/bootpkg.c
FRAME_DOCKERFILE := docker/frame.Dockerfile
SIM_DOCKERFILE := docker/sim.Dockerfile
# Both images build from public inputs only: debian:bookworm pinned by digest
# and apt from the snapshot.debian.org instant in docker/snapshot.sources, with
# exact package versions in each Dockerfile. Tags come from the inputs' hash, so
# a retag of :latest or another branch's image is never used.
FRAME_IMAGE := pf1007-frame-build:$(shell cat $(FRAME_DOCKERFILE) docker/snapshot.sources | sha256sum | awk '{print $$1}')
SIM_IMAGE := pf1007-sim:$(shell cat $(SIM_DOCKERFILE) docker/snapshot.sources | sha256sum | awk '{print $$1}')
IMAGE_DOCKERFILE := docker/image.Dockerfile
IMAGE_BUILD := pf1007-image-build:$(shell cat $(IMAGE_DOCKERFILE) docker/snapshot.sources | sha256sum | awk '{print $$1}')
# armhf glibc is 32-bit time_t unless both of these are set. Host time_t is
# already 64-bit; defining _TIME_BITS=64 there fails the build.
FRAME_TIME_CFLAGS := -D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64

TMP_WRAP := -Wl,--wrap=mkdtemp -Wl,--wrap=mkstemp -Wl,--wrap=mkostemp \
	-Wl,--wrap=mkstemps -Wl,--wrap=mkostemps -Wl,--wrap=fopen \
	-Wl,--wrap=mkdir -Wl,--wrap=creat

.PHONY: all test test-body screenshots screens diff sim sim-build sim-native sim-docker sim-inner frame frame-inner frame-repro frame-dev frame-dev-inner frame-hook-check fonts asan-test jpeg-neon-check print-frame-srcs dev image-toolchain image-kernel image-uboot image-felstub image-userspace image-envtools image-initramfs image-gen image-boot image-boot-body image-sd image-sd-body image-gate-mutations image-emmc-payload wifi-modules

# Host binary with the dev input hook. Not installed by `make frame`.
dev: out/bin/pf1007-flow

all: test

fonts:
	./tools/fonts.sh

$(NATIVE_JPEG):
	./tools/build_jpeg.sh native

test: out/test-photos/wide.jpg out/bin/pf1007-test out/bin/pf1007-asan-unit out/bin/pf1007-tsan \
		out/bin/pf1007-frame-host out/bin/pf1007-timeset out/bin/pf1007-timeset-prod \
		out/bin/pf1007-screens out/bin/pf1007-asan out/bin/pf1007-flow \
		out/fit-photos/A.land.rgb out/obj/stub/backend_stub.o out/obj/mbedtls-client-check.o \
		out/host/fwtool out/host/mkfat16 out/host/streamstat out/bin/pf1007-installer \
		out/bin/pf1007-installer-screens out/bin/pf1007-update-verify
	@sh tests/lib/run_clean_tmp.sh $(MAKE) --no-print-directory test-body

test-body:
	@mkdir -p out
	@sh tests/tmp_leak_scan.sh > out/tmp-before.txt
	./tests/lib/test_tmp_audit.sh
	./tests/lib/test_own_group.sh
	./tests/lib/test_tmpclean.sh
	./tests/lib/test_run_clean_tmp.sh
	./tests/check_sde_relink.sh
	./out/bin/pf1007-test
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=1 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan-unit
	TSAN_OPTIONS=halt_on_error=1 \
		./out/bin/pf1007-tsan
	./out/bin/pf1007-frame-host
	./tests/check_known_failing.sh --self-test
	./tests/check_dev_hook.sh --require-dev
	./out/bin/pf1007-flow
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/flowsssid-run.XXXXXX") && TMPDIR=$$T bash tools/frame/tests/flows-ssid/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/wpagen-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/wpa-gen/hooks-run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/reapply-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/reapply/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/flowsframe-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/flows-frame/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/flowshook-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/flows-frame/hook-user.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/wpa-action-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/wpa-action/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/rebootf-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/reboot-f/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/uilock-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/ui-lock/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/updcommit-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/update-commit/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	T=$$(mktemp -d "$${TMPDIR:-/tmp}/updglue-run.XXXXXX") && TMPDIR=$$T sh tools/frame/tests/update-glue/run.sh; rc=$$?; rm -rf "$$T"; exit $$rc
	./tests/update/test_boot_emmc.sh
	./tests/update/test_static_no_blockwrite.sh
	./tests/update/test_sign_sh.sh
	./tests/update/test_pf_version.sh
	./tests/update/test_sign_pkcs11.sh
	./tests/update/test_sign_yubikey.sh
	./tests/update/test_apply_prod_flags.sh
	./tests/update/test_draft_release.sh
	DESIGN_DIR="$(DESIGN_DIR)" ./out/bin/pf1007-screens --match
	./out/bin/pf1007-installer-screens
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=0 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan
	@sh tests/tmp_leak_scan.sh > out/tmp-after.txt
	@LC_ALL=C comm -13 out/tmp-before.txt out/tmp-after.txt > out/tmp-new.txt
	@if [ -s out/tmp-new.txt ]; then echo "new pf1007-* after make test:"; cat out/tmp-new.txt; exit 1; fi
	./tests/check_dev_hook.sh
	./tests/check_known_failing.sh
	python3 tools/visual_diff.py --self-test
	./tests/check_visual_allow.sh --self-test
	./tests/check_visual_allow.sh
	./tests/check_image_console.sh
	./tests/check_image_applets.sh
	./tests/check_image_gates.sh
	./tests/check_image_arming.sh
	@tmp=$$(mktemp); \
	sed 's/^# CONFIG_TELNETD is not set$$/CONFIG_TELNETD=y/' \
		image/initramfs/busybox.config > "$$tmp"; \
	if ./tests/check_image_applets.sh "$$tmp"; then \
		echo "telnetd deny-list did not fire"; rm -f "$$tmp"; exit 1; \
	fi; \
	rm -f "$$tmp"
	./tests/check_image_tree.sh
	./tests/check_wifi_modules.sh
	./tests/check_aic8800_patches.sh
	./tests/check_image_kernel_config.sh
	./tests/check_image_light.sh
	./tests/dev/test_pf_hw_test.sh
	./tools/check_light_mutations.sh
	./tests/kernel/test_rw_release_gate.sh
	./tests/kernel/test_rw_release_patch.sh
	./tests/check_uboot_backup_defconfig.sh
	./tests/uboot/test_emmc_config_check.sh
	./tests/uboot/test_emmc_env_check.sh
	./tests/uboot/test_emmc_spl_check.sh
	./tests/uboot/test_spl_mmc2_legacy.sh
	./tests/uboot/test_emmc_fixture_leak.sh
	./tests/uboot/test_emmc_env_flags_source.sh
	./tests/uboot/test_emmc_env_override_sandbox.sh
	./tests/uboot/test_sd_env_override_sandbox.sh
	./tests/uboot/test_boot0_pin_file.sh
	./tests/uboot/test_boot0_pin_commit.sh
	./tests/fw/test_fwtool.sh
	./tests/fw/test_dev_extract.sh
	./tests/fw/test_release_has_no_firmware.sh
	./tests/fw/test_firmware_modes.sh
	./tests/fw/test_release_pipeline.sh
	./tests/fw/test_mkfat16.sh
	./tests/fw/test_sd_env_fat_image.sh
	./tests/fw/test_streamstat.sh
	./tests/fw/test_streamstat_progress.sh
	./tests/check_sha256_asm_pin.sh
	PF_REQUIRE_KAT=1 ./tests/fw/test_streamstat_armv7.sh
	./tests/fw/test_image_modes.sh
	./tests/check_no_repo_stubs.sh
	./tests/installer/test_resume.sh
	./tests/installer/test_errors.sh
	./tests/installer/test_err_subcodes.sh
	./tests/installer/test_report_on_e01.sh
	./tests/installer/test_layout.sh
	./tests/installer/test_no_wifi.sh
	./tests/installer/test_sanitize.sh
	./tests/installer/test_issue_form.sh
	./tests/installer/test_unknown_hash.sh
	./tests/installer/test_qr.sh
	./tests/installer/test_progress_ui.sh
	./tests/installer/test_checking_ui.sh
	./tests/installer/test_lib_in_initramfs.sh
	./tests/installer/test_ui_return.sh
	./tests/installer/test_consent_backup_id.sh
	# LVGL objects are already built by out/bin/pf1007-installer-screens above.
	./tests/installer/test_manifest_raw.sh
	./tests/installer/test_confirm_lock.sh
	./tests/installer/test_checking_screens.sh
	./tests/installer/test_checking_cases.sh
	./tests/installer/test_checking_flow.sh
	./tests/installer/test_checking_r3.sh
	./tests/installer/test_check_work_ram.sh
	./tests/installer/test_real_extract_fwtool_reg.sh
	./tests/installer/test_boot_cmd_firstboot.sh
	./tests/installer/test_init_firstboot_token.sh
	./tests/installer/test_wdt_budget.sh
	./tests/installer/test_trace.sh
	./tests/installer/test_ui_event_log.sh
	./tests/installer/test_boot_log_append.sh
	./tests/installer/test_fsync.sh
	./tests/installer/test_mount_required.sh
	./tests/installer/test_diag_channels.sh
	./tests/installer/test_layout_config.sh
	./tests/installer/test_disk_bytes.sh
	./tests/installer/test_layout_env_cpio.sh
	./tests/installer/test_dev_reboot.sh
	./tests/installer/test_mount_timing.sh
	./tests/installer/test_sd_sectors.sh
	./tests/installer/test_addp3.sh
	./tests/installer/test_p3_node.sh
	./tests/installer/test_p3_resume.sh
	./tests/installer/test_mbr_guard.sh
	./tests/installer/test_p3_resume_hw.sh
	./tests/installer/test_mkfs_format.sh
	./tests/installer/test_mkfs_busybox.sh
	./tests/installer/test_addp3_cpio.sh
	./tests/installer/test_emmc_stock_block.sh
	./tests/installer/test_block_whitelist.sh
	./tests/installer/test_p3_lostfound_resume.sh
	./tests/installer/test_space_hw.sh
	./tests/installer/test_extract_cleanup.sh
	./tests/installer/test_extract_prefix.sh
	./tests/installer/test_gz_hash_skip.sh
	./tests/installer/test_emmc_write_tripwire.sh
	./tests/installer/test_emmc_path_gate.sh
	./tests/installer/test_emmc_prod_gate.sh
	./tests/installer/test_emmc_boot_proof.sh
	./tests/installer/test_emmc_rw_release.sh
	./tests/installer/test_ofd_sync.sh
	./tests/installer/test_ofd_guards.sh
	./tests/installer/test_emmc_dd_fail.sh
	./tests/installer/test_emmc_dd_clobber.sh
	./tests/installer/test_init_unset_env.sh
	./tests/installer/test_emmc_prod_env_seams.sh
	./tests/installer/test_init_firmware_gate.sh
	./tests/emmc/test_install_layout.sh
	./tests/emmc/test_install_resume.sh
	./tests/emmc/test_install_errors.sh
	./tests/emmc/test_install_real_manifest.sh
	./tests/emmc/test_reinstall_identity.sh
	./tests/emmc/test_install_stage_space.sh
	./tests/emmc/test_standalone_medium.sh
	./tests/emmc/test_firmware_load.sh
	./tests/emmc/test_standalone_seed.sh
	./tests/emmc/test_no_never_list.sh
	./tests/emmc/test_dts.sh
	./tests/emmc/test_payload_dtb.sh
	./tests/emmc/test_boot0_pin.sh
	./tests/emmc/test_boot0_request.sh
	./tests/emmc/test_sd_env_bad_crc.sh
	./tests/emmc/test_boot0_flag_never_set.sh
	./tests/emmc/test_sd_env_measure.sh
	./tests/emmc/test_sd_env_arming.sh
	./tests/emmc/test_arming_requires_record_and_pin.sh
	./tests/emmc/test_arming_status.sh
	./tests/emmc/test_sd_env_pack.sh
	./tests/emmc/test_sd_env_fat_part.sh
	./tests/installer/test_boot0_pin_ship.sh
	./tests/installer/test_frame_no_env_seams.sh
	./tests/installer/test_install_preflight.sh
	./tests/installer/test_install_full_verify.sh
	./tests/installer/test_debugfs_cpio.sh
	./tests/installer/test_debugfs_host.sh
	./tools/check_installer_mutations.sh
	./tools/check_rw_release_mutations.sh
	./tools/check_update_mutations.sh
	PF_REQUIRE_KAT=1 ./tools/check_sha_mutations.sh
	$(MAKE) frame-hook-check

asan-test: out/bin/pf1007-asan out/bin/pf1007-timeset out/bin/pf1007-timeset-prod out/test-photos/wide.jpg
	ASAN_OPTIONS=detect_stack_use_after_return=1:halt_on_error=1:detect_leaks=0 \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		./out/bin/pf1007-asan

out/bin/pf1007-asan: $(ASAN_OBJS) $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=address,undefined -o $@ $(ASAN_OBJS) $(NATIVE_JPEG) \
		$(TMP_WRAP) -Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

out/bin/pf1007-timeset: src/net/timeset_main.c src/net/timepol.c src/net/timepol.h src/net/clock.h src/net/clock.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ src/net/timeset_main.c src/net/timepol.c src/net/clock.c

# Same defines as the frame helper: no PF_TIMESET_TEST, so a floor-file
# path argument is usage. Host time_t is already 64-bit.
out/bin/pf1007-timeset-prod: src/net/timeset_main.c src/net/timepol.c src/net/timepol.h src/net/clock.h
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -O2 -DPF_TARGET_FRAME \
		-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-o $@ src/net/timeset_main.c src/net/timepol.c

# Host check for tools/release/sign.sh. Not installed on the frame.
out/bin/pf1007-update-verify: tests/update/verify_main.c src/update/manifest.c \
		src/update/pubkey.c src/update/state.c src/update/manifest.h \
		src/update/pubkey.h src/update/state.h | $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ tests/update/verify_main.c src/update/manifest.c \
		src/update/pubkey.c src/update/state.c \
		-Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm

# Network objects need the test mbedtls config and the build epoch.
# The UI objects stay on CFLAGS_LV. A shorter stem wins over out/obj/asan/%.o.
out/obj/asan/src/net/%.o: src/net/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/src/sources/%.o: src/sources/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/test_net.o: tests/test_net.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

# Update objects and test_update.c call mbedtls. The generic asan rule does not.
out/obj/asan/tools/update/%.o: tools/update/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/src/update/%.o: src/update/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/test_update.o: tests/test_update.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/test_update_svc.o: tests/test_update_svc.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/test_apply.o: tests/test_apply.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/test_sec.o: tests/test_sec.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/mock_net.o: tests/mock_net.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/fuzz_dns.o: tests/fuzz_dns.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/fuzz_json.o: tests/fuzz_json.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/fuzz_url.o: tests/fuzz_url.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/tests/fuzz_wpa.o: tests/fuzz_wpa.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

# wpa_ctrl.c calls mbedtls. The generic asan rule has no mbedtls headers.
out/obj/asan/backend/wpa_ctrl.o: backend/wpa_ctrl.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/backend/backend_fake.o: backend/backend_fake.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SOURCE_LIVE -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

# source_live.c includes clock.h, which refuses to compile without this.
# PF_TEST: pf1007-asan calls pf_source_live_test_point. make frame does not.
out/obj/asan/backend/source_live.o: backend/source_live.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) -DPF_TEST -O1 -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_TEST -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-asan-unit: $(ASAN_UNIT_OBJS) out/obj/asan-unit/platform/dev_hook.o \
		out/obj/asan-unit/platform/fbdev_main.o out/obj/asan-unit/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=address,undefined -o $@ $(ASAN_UNIT_OBJS) out/obj/asan-unit/platform/dev_hook.o \
		out/obj/asan-unit/platform/fbdev_main.o out/obj/asan-unit/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) \
		$(TMP_WRAP) -Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

out/obj/asan-unit/platform/dev_hook.o: platform/dev_hook.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-DPF_DEV_HOOK -MMD -MP -c $< -o $@

# Same lock objects as pf1007-test. PF_TEST renames main and blocks device
# opens. Not the frame recipe.
out/obj/asan-unit/platform/fbdev_main.o: platform/fbdev_main.c platform/fbdev_test.h | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan-unit/tests/fbdev_lock_stubs.o: tests/fbdev_lock_stubs.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/asan-unit/%.o: %.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-tsan: $(TSAN_OBJS) out/obj/tsan/platform/dev_hook.o \
		out/obj/tsan/platform/fbdev_main.o out/obj/tsan/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -fsanitize=thread -o $@ $(TSAN_OBJS) out/obj/tsan/platform/dev_hook.o \
		out/obj/tsan/platform/fbdev_main.o out/obj/tsan/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) \
		$(TMP_WRAP) -Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

out/obj/tsan/platform/dev_hook.o: platform/dev_hook.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
		-DPF_DEV_HOOK -MMD -MP -c $< -o $@

out/obj/tsan/platform/fbdev_main.o: platform/fbdev_main.c platform/fbdev_test.h | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/tsan/tests/fbdev_lock_stubs.o: tests/fbdev_lock_stubs.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/obj/tsan/%.o: %.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -O1 -g -fsanitize=thread -fno-omit-frame-pointer \
		-MMD -MP -c $< -o $@

out/bin/pf1007-frame-host: $(FRAME_HOST_OBJS) $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(FRAME_HOST_OBJS) $(NATIVE_JPEG) \
		-Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

# source_live.c includes clock.h, which refuses to compile without this.
out/obj/framehost/backend/source_live.o: backend/source_live.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS -DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-MMD -MP -c $< -o $@

# wpa_ctrl.c derives the PSK with mbedtls PBKDF2 (PR #9); build it against the host mbedtls.
out/obj/framehost/backend/wpa_ctrl.o: backend/wpa_ctrl.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS \
		-DMBEDTLS_CONFIG_FILE=\"$(CURDIR)/tests/pf_mbedtls_srv_config.h\" \
		-I$(CURDIR)/out/mbedtls/testsrv/include -MMD -MP -c $< -o $@

# source_live.c calls the synology fetcher. Same defines as the test objects:
# epoch and the host mbedtls config, not PF_TARGET_FRAME. A shorter stem wins
# over out/obj/framehost/%.o.
out/obj/framehost/src/net/%.o: src/net/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -MMD -MP -c $< -o $@

# Same mbedtls flags as src/net. The generic framehost rule has no mbedtls headers.
out/obj/framehost/src/update/%.o: src/update/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -MMD -MP -c $< -o $@

out/obj/framehost/src/sources/%.o: src/sources/%.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -MMD -MP -c $< -o $@

# PF_TEST: the headless hooks live behind that flag. This binary is the host
# gate, not the image.
out/obj/framehost/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS -DPF_TEST -MMD -MP -c $< -o $@

out/bin/pf1007-jpeg-pixels: tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c $(NATIVE_JPEG) -lm

jpeg-neon-check: out/bin/pf1007-jpeg-pixels out/test-photos/wide.jpg
	./tools/jpeg_neon_check.sh

out/test-photos/wide.jpg: tools/gen_test_photos.py
	python3 tools/gen_test_photos.py out/test-photos

out/bin/pf1007-test: $(TEST_OBJS) out/obj/test/platform/dev_hook.o \
		out/obj/test/platform/fbdev_main.o out/obj/test/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(TEST_OBJS) out/obj/test/platform/dev_hook.o \
		out/obj/test/platform/fbdev_main.o out/obj/test/tests/fbdev_lock_stubs.o \
		$(NATIVE_JPEG) $(TMP_WRAP) \
		-Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

# pf_fbdev_main for the lock test. PF_TARGET_FRAME exposes the fbdev prototypes.
# PF_TEST renames main and blocks device opens. Not the frame recipe.
FBDEV_TEST_CFLAGS := $(CFLAGS_TEST) -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE \
	-Ithird_party/lvgl -DPF_TARGET_FRAME

out/obj/test/platform/fbdev_main.o: platform/fbdev_main.c platform/fbdev_test.h | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -MMD -MP -c $< -o $@

out/obj/test/tests/fbdev_lock_stubs.o: tests/fbdev_lock_stubs.c | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(FBDEV_TEST_CFLAGS) -MMD -MP -c $< -o $@

out/obj/test/platform/dev_hook.o: platform/dev_hook.c | $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -DPF_DEV_HOOK -MMD -MP -c $< -o $@

$(MBEDTLS_TESTSRV): tools/build_mbedtls.sh third_party/mbedtls/mbedtls-3.6.7.tar.bz2 \
		src/net/pf_mbedtls_config.h tests/pf_mbedtls_srv_config.h
	./tools/build_mbedtls.sh testsrv

out/obj/mbedtls-client-check.o: tests/check_mbedtls_config.c src/net/pf_mbedtls_config.h | $(MBEDTLS_TESTSRV)
	$(CC) -std=c11 -Wall -Wextra -Werror \
		-DMBEDTLS_CONFIG_FILE=\"$(CURDIR)/src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/testsrv/include \
		-c tests/check_mbedtls_config.c -o $@

out/obj/test/%.o: %.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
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

out/gen/placeholders.c: tools/embed_placeholders.py \
		assets/screen-photos/A.land.jpg assets/screen-photos/A.port.jpg \
		assets/screen-photos/B.land.jpg assets/screen-photos/B.port.jpg \
		assets/screen-photos/C.land.jpg assets/screen-photos/C.port.jpg
	python3 tools/embed_placeholders.py assets/screen-photos out/gen/placeholders.c

out/gen/standin_10.c: tools/embed_standin.py assets/standin/land.rgb.z \
		assets/standin/port.rgb.z assets/standin/size.json
	python3 tools/embed_standin.py

out/bin/pf1007-prescale: photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -o $@ photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c $(NATIVE_JPEG) -lm

out/bin/pf1007-screens: $(SCREEN_OBJS) $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(SCREEN_OBJS) $(NATIVE_JPEG) $(TMP_WRAP) -lm -pthread

out/obj/screen/%.o: %.c | $(NATIVE_JPEG)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -DPF_SCREENSHOTS -DPF_TEST -MMD -MP -c $< -o $@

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
	$(CC) $(CFLAGS_LV) -DPF_TARGET_SIM -DPF_DEV_HOOK $(shell pkg-config --cflags sdl2) -MMD -MP -c $< -o $@

sim-docker: out/gen/placeholders.c out/gen/standin_10.c
	@if ! docker image inspect '$(SIM_IMAGE)' >/dev/null 2>&1; then \
		docker build -t '$(SIM_IMAGE)' -f $(SIM_DOCKERFILE) docker; \
	fi
	docker run --rm --network=none -u $$(id -u):$$(id -g) -v $$PWD:/src -w /src $(SIM_IMAGE) \
		sh -c './tools/build_jpeg.sh sim && make -j$$(nproc) sim-inner JPEG_PREFIX=out/libjpeg/sim'

sim-inner:
	$(MAKE) -j$$(nproc) sim-native CC=gcc

sim: sim-build
	@if pkg-config --exists sdl2; then ./out/bin/pf1007-sim; \
	else docker run --rm --network=none -u $$(id -u):$$(id -g) -e DISPLAY -v /tmp/.X11-unix:/tmp/.X11-unix -v $$PWD:/src -w /src $(SIM_IMAGE) ./out/bin/pf1007-sim; fi

frame: out/gen/placeholders.c out/gen/standin_10.c
	@mkdir -p out/frame out/obj/frame
	@if ! docker image inspect '$(FRAME_IMAGE)' >/dev/null 2>&1; then \
		docker build -t '$(FRAME_IMAGE)' -f $(FRAME_DOCKERFILE) docker; \
	fi
	docker run --rm --network=none $(FRAME_IMAGE) sh -c 'echo "toolchain gcc $$(arm-linux-gnueabihf-gcc -dumpfullversion 2>/dev/null || arm-linux-gnueabihf-gcc -dumpversion)"; arm-linux-gnueabihf-gcc --version | head -1; arm-linux-gnueabihf-ld --version | head -1; dpkg-query -W gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf libc6-dev-armhf-cross cmake'
	docker run --rm --network=none -u $$(id -u):$$(id -g) -e SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-e PF_BUILD_SHA=$(PF_BUILD_SHA) -e LC_ALL=C -e TZ=UTC \
		-v $$PWD:/src -w /src $(FRAME_IMAGE) \
		sh -c 'umask 022; ./tools/build_jpeg.sh armhf && ./tools/build_mbedtls.sh armhf && make -j$$(nproc) frame-inner CC=arm-linux-gnueabihf-gcc JPEG_PREFIX=out/libjpeg/armhf'
	sha256sum out/frame/pf1007-ui out/frame/pf1007-prescale
	@echo "pf1007-prescale bytes $$(wc -c < out/frame/pf1007-prescale)"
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
	cp -f third_party/certs/ca-certificates-20260601.crt out/frame/share/pf1007/pf1007-ca.pem
	cp -f tools/frame/udhcpc.script out/frame/share/pf1007/udhcpc.script
	chmod 0755 out/frame/share/pf1007/udhcpc.script
	@echo "CA sha check"
	@ok=1; \
	for f in out/frame/share/pf1007/pf1007-ca.pem; do \
	  got=$$(sha256sum "$$f" | awk '{print $$1}'); \
	  want=$$(awk '$$0 == "third_party/certs/ca-certificates-20260601.crt" {getline; if ($$1 == "sha256") {print $$2; exit}}' third_party/LOCK); \
	  if [ -z "$$want" ] || [ "$$got" != "$$want" ]; then \
	    echo "CA sha mismatch $$f"; echo "got  $$got"; echo "want $$want"; \
	    ok=0; \
	  fi; \
	done; \
	test "$$ok" = 1
	@echo "CA sha check ok"
	@echo "OFL install path: /usr/share/doc/pf1007/fonts/"
	@echo "defaults install path: /usr/share/pf1007/defaults/"
	@echo "CA install path: /usr/share/pf1007/pf1007-ca.pem"
	@echo "timeset install path: /usr/lib/pf1007 mode 0755 root:root; /usr/lib/pf1007/pf1007-timeset mode 4750 root:pf1007 (installed by tools/frame/install-timeset.sh)"
	mkdir -p out/frame/share/pf1007
	cp -f tools/frame/install.manifest out/frame/share/pf1007/install.manifest
	@echo "install manifest"
	@cat out/frame/share/pf1007/install.manifest
	./tests/check_dev_hook.sh

# Same image and toolchain as `frame`. Output is only out/frame-dev/.
frame-dev: out/gen/placeholders.c out/gen/standin_10.c
	@mkdir -p out/frame-dev/obj
	@if ! docker image inspect '$(FRAME_IMAGE)' >/dev/null 2>&1; then \
		docker build -t '$(FRAME_IMAGE)' -f $(FRAME_DOCKERFILE) docker; \
	fi
	docker run --rm --network=none $(FRAME_IMAGE) sh -c 'echo "toolchain gcc $$(arm-linux-gnueabihf-gcc -dumpfullversion 2>/dev/null || arm-linux-gnueabihf-gcc -dumpversion)"; arm-linux-gnueabihf-gcc --version | head -1; arm-linux-gnueabihf-ld --version | head -1; dpkg-query -W gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf libc6-dev-armhf-cross cmake'
	docker run --rm --network=none -u $$(id -u):$$(id -g) -e SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-e PF_BUILD_SHA=$(PF_BUILD_SHA) -e LC_ALL=C -e TZ=UTC \
		-v $$PWD:/src -w /src $(FRAME_IMAGE) \
		sh -c 'umask 022; ./tools/build_jpeg.sh armhf && ./tools/build_mbedtls.sh armhf && make -j$$(nproc) frame-dev-inner CC=arm-linux-gnueabihf-gcc JPEG_PREFIX=out/libjpeg/armhf'
	sha256sum out/frame-dev/pf1007-ui

frame-hook-check:
	@if [ -e out/frame/pf1007-ui ]; then \
		bytes=$$(stat -c %s out/frame/pf1007-ui); \
		if [ "$$bytes" -lt 100000 ] || ! nm out/frame/pf1007-ui >/dev/null 2>&1; then \
			rm -f out/frame/pf1007-ui; \
		fi; \
	fi
	$(MAKE) frame
	$(MAKE) frame-dev
	./tests/check_frame_hook.sh

print-frame-srcs:
	@echo $(FRAME_SRCS) | tr ' ' '\n'

# ui/app.c is dropped from the screenshot objects: the flow binary must see
# PF_DEV_HOOK (clock fault, night touch). Screenshot objects stay hook-free.
FLOW_DROP := platform/headless.c tests/test_present.c backend/backend_fake.c ui/app.c
FLOW_BASE := $(filter-out $(FLOW_DROP),$(SCREEN_SRCS))
FLOW_EXTRA := backend/wifi_wpa.c backend/wpa_ctrl.c backend/network.c backend/source_live.c \
	$(NET_SRCS) tests/mock_net.c tests/fake_wpa.c tests/flow_parse.c tests/flow_run.c \
	tests/flow_main.c platform/touch_svc.c platform/dev_hook.c platform/dev_input.c \
	platform/dev_hook_ui.c ui/app.c
FLOW_BASE_OBJS := $(patsubst %.c,out/obj/screen/%.o,$(FLOW_BASE))
FLOW_EXTRA_OBJS := $(patsubst %.c,out/obj/flow/%.o,$(FLOW_EXTRA))
CFLAGS_FLOW := $(CFLAGS_LV) -DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) -DPF_DEV_HOOK -DPF_TEST \
	-DMBEDTLS_CONFIG_FILE=\"$(CURDIR)/tests/pf_mbedtls_srv_config.h\" \
	-I$(CURDIR)/out/mbedtls/testsrv/include

out/bin/pf1007-flow: $(FLOW_BASE_OBJS) $(FLOW_EXTRA_OBJS) $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(FLOW_BASE_OBJS) $(FLOW_EXTRA_OBJS) $(NATIVE_JPEG) $(TMP_WRAP) \
		-Wl,--wrap=clock_gettime \
		-Wl,--start-group $(MBEDTLS_TESTSRV_LIBS) -Wl,--end-group -lm -pthread

out/obj/flow/%.o: %.c $(SDE_STAMP) | $(NATIVE_JPEG) $(MBEDTLS_TESTSRV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_FLOW) -MMD -MP -c $< -o $@

frame-repro:
	./tools/check_repro.sh

frame-inner: out/frame/pf1007-ui out/frame/lib/pf1007/pf1007-timeset out/frame/pf1007-prescale \
	out/frame/fwtool out/frame/streamstat out/frame/addp3 out/frame/pf1007-installer \
	out/frame/pf1007-apply

out/host/fwtool: $(FWTOOL_SRCS) tools/fw/fw.h
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -Itools/fw -o $@ $(FWTOOL_SRCS)

out/host/mkfat16: tools/fw/mkfat16.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -o $@ tools/fw/mkfat16.c

out/host/streamstat: tools/fw/streamstat.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -o $@ tools/fw/streamstat.c

# sha256-armv4.pl only accepts a basename (word.ext). A directory in the
# argument is discarded and the script writes to stdout. Generate twice
# and keep the file only when the two outputs match.
SHA256_PL := third_party/sha256-armv4/sha256-armv4.pl
STREAMSTAT_ASM_CFLAGS := -D__KERNEL__ -D__LINUX_ARM_ARCH__=7 \
	-march=armv7-a -marm -mfpu=neon -mfloat-abi=hard -Wa,--noexecstack

out/gen/sha256-core.S: $(SHA256_PL)
	@mkdir -p out/gen
	cd out/gen && perl ../../$(SHA256_PL) sha256-core.A
	cd out/gen && perl ../../$(SHA256_PL) sha256-core.B
	cmp out/gen/sha256-core.A out/gen/sha256-core.B
	mv out/gen/sha256-core.A out/gen/sha256-core.S
	rm -f out/gen/sha256-core.B

define BUILD_STREAMSTAT_ARM
	@mkdir -p $(dir $@) out/gen
	$(CC) -c $(REPRO_CFLAGS) $(STREAMSTAT_ASM_CFLAGS) \
		-o out/gen/sha256-core.o out/gen/sha256-core.S
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) \
		-Wl,-z,noexecstack \
		-std=c11 -Wall -Wextra -Werror -Os -D_GNU_SOURCE -DPF_SHA256_ARMV7 \
		-march=armv7-a -marm -mfpu=neon -mfloat-abi=hard \
		-o $@ tools/fw/streamstat.c out/gen/sha256-core.o
	chmod 0755 $@
	@rd=$$(printf '%s\n' '$(CC)' | sed 's/gcc$$/readelf/'); \
	obj=out/gen/sha256-core.o; bin=$@; \
	$$rd -S -W "$$obj" | grep -q '[.]note[.]GNU-stack' || { echo "missing .note.GNU-stack"; exit 1; }; \
	if $$rd -S -W "$$obj" | awk '/\.note\.GNU-stack/ { print }' | grep -q 'X'; then \
		echo "executable .note.GNU-stack"; exit 1; \
	fi; \
	if $$rd -l -W "$$bin" | awk '/GNU_STACK/ { print }' | grep -Eq 'RWE'; then \
		echo "executable GNU_STACK in $$bin"; exit 1; \
	fi; \
	if $$rd -s -W "$$bin" | grep -q OPENSSL; then echo "unexpected OPENSSL symbol"; exit 1; fi; \
	$$rd -s -W "$$obj" | grep -w -q sha256_block_data_order || { echo "missing integer symbol"; exit 1; }; \
	$$rd -s -W "$$obj" | grep -w -q sha256_block_data_order_neon || { echo "missing neon symbol"; exit 1; }; \
	if $$rd -S -W "$$bin" | grep -E ' \.(debug|interp)' ; then \
		echo "unexpected section in $$bin"; exit 1; \
	fi
endef

out/frame/streamstat: tools/fw/streamstat.c out/gen/sha256-core.S
	$(BUILD_STREAMSTAT_ARM)

out/kat/streamstat-arm: tools/fw/streamstat.c out/gen/sha256-core.S
	$(BUILD_STREAMSTAT_ARM)

out/host/addp3: tools/fw/addp3.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -o $@ tools/fw/addp3.c

out/bin/pf1007-installer: src/installer/main.c src/installer/screens.c \
		src/installer/screens_copy.c src/installer/qr.c src/installer/ui_log.c \
		src/installer/screens.h src/installer/screens_copy.h src/installer/qr.h \
		src/installer/ui_log.h
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -D_GNU_SOURCE -DPF_INSTALLER_TEST -Isrc/installer \
		-o $@ src/installer/main.c src/installer/screens.c \
		src/installer/screens_copy.c src/installer/qr.c src/installer/ui_log.c

# Host LVGL shots of installer screens. Not linked into frame/frame-dev.
INSTALLER_SCREENS_SRCS := src/installer/screens.c src/installer/screens_copy.c \
	src/installer/qr.c src/installer/ui_log.c tests/test_installer_screens.c
INSTALLER_SCREENS_OBJS := $(patsubst %.c,out/obj/installer-screens/%.o,$(INSTALLER_SCREENS_SRCS))
INSTALLER_SCREENS_LVGL_OBJS := $(patsubst %.c,out/obj/screen/%.o,$(LVGL_SRCS)) \
	out/obj/screen/ui/fonts/pf_font_body.o \
	out/obj/screen/ui/fonts/pf_font_title.o \
	out/obj/screen/ui/fonts/pf_font_title_s.o \
	out/obj/screen/ui/fonts/pf_font_lead.o \
	out/obj/screen/ui/fonts/pf_font_label.o \
	out/obj/screen/ui/fonts/pf_font_meta.o \
	out/obj/screen/ui/fonts/pf_font_action.o \
	out/obj/screen/ui/icons_gen.o \
	out/obj/screen/ui/theme.o \
	out/obj/screen/platform/pngwrite.o \
	out/obj/screen/platform/rotate270.o

out/bin/pf1007-installer-screens: $(INSTALLER_SCREENS_OBJS) $(INSTALLER_SCREENS_LVGL_OBJS)
	@mkdir -p $(dir $@)
	$(CC) -o $@ $(INSTALLER_SCREENS_OBJS) $(INSTALLER_SCREENS_LVGL_OBJS) -lm -pthread

out/obj/installer-screens/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) -Isrc/installer -MMD -MP -c $< -o $@

out/frame/fwtool: $(FWTOOL_SRCS) tools/fw/fw.h
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Werror -Os \
		-D_GNU_SOURCE -Itools/fw -o $@ $(FWTOOL_SRCS)
	chmod 0755 $@

out/frame/addp3: tools/fw/addp3.c
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Werror -Os \
		-D_GNU_SOURCE -o $@ tools/fw/addp3.c
	chmod 0755 $@

INSTALLER_FRAME_SRCS := src/installer/main.c src/installer/screens.c \
	src/installer/screens_copy.c src/installer/qr.c src/installer/ui_log.c \
	ui/fonts/pf_font_body.c ui/fonts/pf_font_title.c ui/fonts/pf_font_title_s.c \
	ui/fonts/pf_font_lead.c ui/fonts/pf_font_label.c ui/fonts/pf_font_meta.c \
	ui/fonts/pf_font_action.c ui/icons_gen.c ui/theme.c \
	platform/rotate270.c $(LVGL_SRCS) \
	third_party/lvgl/src/drivers/display/fb/lv_linux_fbdev.c \
	third_party/lvgl/src/drivers/evdev/lv_evdev.c

out/frame/pf1007-installer: $(INSTALLER_FRAME_SRCS) src/installer/screens.h \
		src/installer/screens_copy.h src/installer/qr.h src/installer/ui_log.h
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Werror -Wno-error=cpp -Os \
		-D_GNU_SOURCE -DPF_TARGET_FRAME -DLV_CONF_INCLUDE_SIMPLE -I. -Iui -Iplatform \
		-Isrc/installer -Ithird_party/lvgl \
		-o $@ $(INSTALLER_FRAME_SRCS) -lm
	chmod 0755 $@

# Offline slot writer. The initramfs list installs it as /usr/sbin/pf1007-apply mode 0700.
APPLY_FRAME_SRCS := tools/update/apply_main.c tools/update/apply.c tools/update/envops.c \
	src/update/manifest.c src/update/pubkey.c src/update/state.c

out/frame/pf1007-apply: $(APPLY_FRAME_SRCS) tools/update/apply.h tools/update/envops.h \
		src/update/manifest.h src/update/pubkey.h src/update/state.h | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Werror -Wno-error=cpp -Os \
		-D_GNU_SOURCE -DPF_TARGET_FRAME \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I. -I$(CURDIR)/out/mbedtls/armhf/include \
		-o $@ $(APPLY_FRAME_SRCS) \
		-Wl,--start-group $(MBEDTLS_ARM_LIBS) -Wl,--end-group -lm -pthread
	chmod 0755 $@

# Static armhf prescaler. No PF_BUILD_SHA and no SOURCE_DATE_EPOCH: those would
# change the hash. The parent sets the address cap, nice, and affinity.
out/frame/pf1007-prescale: photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c $(JPEG_LIB)
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Os \
		-D_GNU_SOURCE -DPF_TARGET_FRAME -I. -Iphoto $(JPEG_INC) \
		-o $@ photo/prescale_main.c photo/prescale.c photo/exif.c photo/decoder_jpeg.c \
		$(JPEG_LIB) -lm
	chmod 0755 $@

# No PF_TIMESET_TEST: a floor-file path argument is usage.
out/frame/lib/pf1007/pf1007-timeset: src/net/timeset_main.c src/net/timepol.c src/net/timepol.h src/net/clock.h
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_CFLAGS) $(REPRO_LDFLAGS) $(FRAME_TIME_CFLAGS) -std=c11 -Wall -Wextra -Os \
		-D_GNU_SOURCE -DPF_TARGET_FRAME -DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-o $@ src/net/timeset_main.c src/net/timepol.c
	chmod 0750 $@

out/frame/pf1007-ui: $(FRAME_OBJS) $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_LDFLAGS) -o $@ $(FRAME_OBJS) $(JPEG_LIB) \
		-Wl,--start-group $(MBEDTLS_ARM_LIBS) -Wl,--end-group -lm -pthread

$(MBEDTLS_ARM): tools/build_mbedtls.sh third_party/mbedtls/mbedtls-3.6.7.tar.bz2 src/net/pf_mbedtls_config.h
	./tools/build_mbedtls.sh armhf

out/obj/frame/src/%.o: src/%.c $(SDE_STAMP) | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -Os \
		-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

out/obj/frame/backend/wpa_ctrl.o: backend/wpa_ctrl.c | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -Os \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

# source_live.c includes clock.h. The src/ rule carries the epoch; this one did not.
out/obj/frame/backend/source_live.o: backend/source_live.c | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -Os \
		-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

out/obj/frame/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -Os -MMD -MP -c $< -o $@

out/obj/frame/platform/ready.o: platform/ready.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -Os \
		-DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" -MMD -MP -c $< -o $@

out/obj/test/platform/ready.o: platform/ready.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_TEST) -DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" -MMD -MP -c $< -o $@

frame-dev-inner: out/frame-dev/pf1007-ui

out/frame-dev/pf1007-ui: $(FRAME_DEV_OBJS) $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) -static $(REPRO_LDFLAGS) -o $@ $(FRAME_DEV_OBJS) $(JPEG_LIB) \
		-Wl,--start-group $(MBEDTLS_ARM_LIBS) -Wl,--end-group -lm -pthread

out/frame-dev/obj/src/%.o: src/%.c $(SDE_STAMP) | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -DPF_DEV_HOOK -Os \
		-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

out/frame-dev/obj/backend/wpa_ctrl.o: backend/wpa_ctrl.c | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -DPF_DEV_HOOK -Os \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

out/frame-dev/obj/backend/source_live.o: backend/source_live.c | $(MBEDTLS_ARM)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -DPF_DEV_HOOK -Os \
		-DPF_SOURCE_DATE_EPOCH=$(SOURCE_DATE_EPOCH) \
		-DMBEDTLS_CONFIG_FILE=\"src/net/pf_mbedtls_config.h\" \
		-I$(CURDIR)/out/mbedtls/armhf/include \
		-MMD -MP -c $< -o $@

out/frame-dev/obj/platform/ready.o: platform/ready.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -DPF_DEV_HOOK -Os \
		-DPF_BUILD_SHA=\"$(PF_BUILD_SHA)\" -MMD -MP -c $< -o $@

out/frame-dev/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_LV) $(REPRO_CFLAGS) $(FRAME_TIME_CFLAGS) -DPF_TARGET_FRAME -DPF_DEV_HOOK -Os -MMD -MP -c $< -o $@

# Normal prerequisite, not order-only. Pattern rules name $(SDE_STAMP) on the
# source line so $< stays the .c file. The stamp is not a compiler input.
out/bin/pf1007-timeset: $(SDE_STAMP)
out/bin/pf1007-timeset-prod: $(SDE_STAMP)
out/bin/pf1007-update-verify: $(SDE_STAMP)
out/bin/pf1007-jpeg-pixels: $(SDE_STAMP)
out/bin/pf1007-prescale: $(SDE_STAMP)
out/bin/pf1007-test: $(SDE_STAMP)
out/bin/pf1007-asan: $(SDE_STAMP)
out/bin/pf1007-asan-unit: $(SDE_STAMP)
out/bin/pf1007-tsan: $(SDE_STAMP)
out/bin/pf1007-frame-host: $(SDE_STAMP)
out/bin/pf1007-flow: $(SDE_STAMP)
out/frame/lib/pf1007/pf1007-timeset: $(SDE_STAMP)
out/frame/pf1007-ui: $(SDE_STAMP)
out/frame-dev/pf1007-ui: $(SDE_STAMP)
out/obj/asan/tests/test_net.o: $(SDE_STAMP)
out/obj/asan/tests/test_update.o: $(SDE_STAMP)
out/obj/asan/tests/test_update_svc.o: $(SDE_STAMP)
out/obj/asan/tests/test_apply.o: $(SDE_STAMP)
out/obj/asan/tests/test_sec.o: $(SDE_STAMP)
out/obj/asan/tests/mock_net.o: $(SDE_STAMP)
out/obj/asan/tests/fuzz_dns.o: $(SDE_STAMP)
out/obj/asan/tests/fuzz_json.o: $(SDE_STAMP)
out/obj/asan/tests/fuzz_url.o: $(SDE_STAMP)
out/obj/asan/tests/fuzz_wpa.o: $(SDE_STAMP)
out/obj/asan/backend/wpa_ctrl.o: $(SDE_STAMP)
out/obj/asan/backend/source_live.o: $(SDE_STAMP)
out/obj/asan-unit/platform/dev_hook.o: $(SDE_STAMP)
out/obj/asan-unit/platform/fbdev_main.o: $(SDE_STAMP)
out/obj/asan-unit/tests/fbdev_lock_stubs.o: $(SDE_STAMP)
out/obj/tsan/platform/dev_hook.o: $(SDE_STAMP)
out/obj/tsan/platform/fbdev_main.o: $(SDE_STAMP)
out/obj/tsan/tests/fbdev_lock_stubs.o: $(SDE_STAMP)
out/obj/framehost/backend/source_live.o: $(SDE_STAMP)
out/obj/test/platform/fbdev_main.o: $(SDE_STAMP)
out/obj/test/tests/fbdev_lock_stubs.o: $(SDE_STAMP)
out/obj/test/platform/dev_hook.o: $(SDE_STAMP)
out/obj/test/platform/ready.o: $(SDE_STAMP)
out/obj/stub/backend_stub.o: $(SDE_STAMP)
out/obj/frame/backend/source_live.o: $(SDE_STAMP)
out/frame-dev/obj/backend/source_live.o: $(SDE_STAMP)

# PF_DEV_CONSOLE=1 must be a make command-line argument. An environment value
# other than 0 is refused here, including under make -n. Scripts also require
# PF_DEV_CONSOLE_CONFIRM=1, which this file sets only for that command line.
ifneq ($(filter environment environment override,$(origin PF_DEV_CONSOLE)),)
ifneq ($(PF_DEV_CONSOLE),0)
$(error pass PF_DEV_CONSOLE=1 on the make command line)
endif
endif
PF_DEV_CONSOLE ?= 0
PF_DEV_CONSOLE_CONFIRM :=
ifeq ($(origin PF_DEV_CONSOLE),command line)
ifeq ($(PF_DEV_CONSOLE),1)
PF_DEV_CONSOLE_CONFIRM := 1
endif
endif
# mutation-anchor: fw-mode-exclusive
ifneq ($(origin PF_NO_FIRMWARE),undefined)
ifneq ($(strip $(PF_FIRMWARE_DIR)),)
$(error PF_FIRMWARE_DIR and PF_NO_FIRMWARE cannot be set together)
endif
endif
# mutation-anchor: fw-mode-exclusive-end
# mutation-anchor: fw-dir-cmdline
ifneq ($(filter environment environment override,$(origin PF_FIRMWARE_DIR)),)
ifneq ($(strip $(PF_FIRMWARE_DIR)),)
$(error pass PF_FIRMWARE_DIR on the make command line)
endif
endif
# mutation-anchor: fw-dir-cmdline-end
PF_FIRMWARE_CONFIRM :=
# mutation-anchor: fw-confirm-make
ifeq ($(origin PF_FIRMWARE_DIR),command line)
ifneq ($(strip $(PF_FIRMWARE_DIR)),)
PF_FIRMWARE_CONFIRM := 1
endif
endif
# mutation-anchor: fw-confirm-make-end
# mutation-anchor: devfw-gen-out
ifneq ($(strip $(PF_FIRMWARE_DIR)),)
ifeq ($(origin PF_GEN_OUT),undefined)
ifeq ($(PF_DEV_CONSOLE),1)
PF_GEN_OUT := $(CURDIR)/out/image-devconsole-devfw
else
PF_GEN_OUT := $(CURDIR)/out/image-devfw
endif
endif
endif
# mutation-anchor: devfw-gen-out-end
ifeq ($(PF_DEV_CONSOLE),1)
PF_GEN_OUT ?= $(CURDIR)/out/image-devconsole
else
PF_GEN_OUT ?= $(CURDIR)/out/image
endif
PF_EMMC_TARGET ?= install
PF_EMMC_BOOT0 ?= uboot
IMAGE_SH_ENV = PF_DEV_CONSOLE='$(PF_DEV_CONSOLE)' PF_DEV_CONSOLE_CONFIRM='$(PF_DEV_CONSOLE_CONFIRM)' PF_GEN_OUT='$(PF_GEN_OUT)' PF_FIRMWARE_DIR='$(PF_FIRMWARE_DIR)' PF_FIRMWARE_CONFIRM='$(PF_FIRMWARE_CONFIRM)' PF_EMMC_TARGET='$(PF_EMMC_TARGET)' PF_EMMC_BOOT0='$(PF_EMMC_BOOT0)'
pf_dev_console_banner = printf '%s\n' '' '========' 'DEV CONSOLE BUILD: root shell on USB serial. Not for release.' '========' '' >&2

image-toolchain:
	@if ! docker image inspect '$(IMAGE_BUILD)' >/dev/null 2>&1; then \
		docker build -t '$(IMAGE_BUILD)' -f $(IMAGE_DOCKERFILE) docker; \
	fi

image-kernel: image-toolchain
	$(IMAGE_SH_ENV) ./image/kbuild.sh

image-uboot: image-toolchain
	$(IMAGE_SH_ENV) ./image/ubuild.sh

image-emmc-payload:
	PF_EMMC_BOOT0='$(PF_EMMC_BOOT0)' ./image/emmc-payload.sh

image-felstub: image-toolchain
	$(IMAGE_SH_ENV) ./image/felbuild.sh

image-userspace: image-toolchain
	$(IMAGE_SH_ENV) ./image/userspace.sh

image-envtools: image-toolchain
	$(IMAGE_SH_ENV) ./image/envtools.sh

wifi-modules: image-kernel
	$(IMAGE_SH_ENV) ./image/wifi-modules.sh

image-initramfs: image-kernel image-uboot image-felstub image-userspace image-envtools wifi-modules
	$(MAKE) frame
	PF_REQUIRE_REAL_UBOOT_EMMC=1 $(IMAGE_SH_ENV) ./image/initramfs/gen.sh
	$(IMAGE_SH_ENV) ./image/initramfs/pack.sh

image-gen:
	PF_REQUIRE_REAL_UBOOT_EMMC=1 $(IMAGE_SH_ENV) ./image/initramfs/gen.sh

ifeq ($(PF_DEV_CONSOLE),1)
image-boot:
	@$(pf_dev_console_banner)
	$(MAKE) image-boot-body PF_DEV_CONSOLE='$(PF_DEV_CONSOLE)' PF_DEV_CONSOLE_CONFIRM='$(PF_DEV_CONSOLE_CONFIRM)' PF_GEN_OUT='$(PF_GEN_OUT)' PF_FIRMWARE_DIR='$(PF_FIRMWARE_DIR)' PF_FIRMWARE_CONFIRM='$(PF_FIRMWARE_CONFIRM)'
	@$(pf_dev_console_banner)
image-sd:
	@$(pf_dev_console_banner)
	$(MAKE) image-sd-body PF_DEV_CONSOLE='$(PF_DEV_CONSOLE)' PF_DEV_CONSOLE_CONFIRM='$(PF_DEV_CONSOLE_CONFIRM)' PF_GEN_OUT='$(PF_GEN_OUT)' PF_FIRMWARE_DIR='$(PF_FIRMWARE_DIR)' PF_FIRMWARE_CONFIRM='$(PF_FIRMWARE_CONFIRM)'
	@$(pf_dev_console_banner)
else
image-boot: image-boot-body
image-sd: image-boot
	$(IMAGE_SH_ENV) ./image/mk-sd-image.sh
	./tests/check_image_arming.sh '$(PF_GEN_OUT)'
endif

image-boot-body: image-initramfs
	PF_REQUIRE_REAL_UBOOT_EMMC=1 $(IMAGE_SH_ENV) ./image/pack-boot.sh

image-sd-body: image-boot
	$(IMAGE_SH_ENV) ./image/mk-sd-image.sh

# Slower than make test: copies the tree and deletes each gate in turn.
image-gate-mutations:
	./tools/check_image_gate_mutations.sh

-include $(TEST_OBJS:.o=.d) $(SCREEN_OBJS:.o=.d) $(SIM_OBJS:.o=.d) $(FRAME_OBJS:.o=.d) $(ASAN_OBJS:.o=.d) \
	$(FLOW_EXTRA_OBJS:.o=.d) $(FRAME_DEV_OBJS:.o=.d) $(FRAME_HOST_OBJS:.o=.d) \
	$(ASAN_UNIT_OBJS:.o=.d) $(TSAN_OBJS:.o=.d) $(INSTALLER_SCREENS_OBJS:.o=.d) \
	out/obj/stub/backend_stub.d out/obj/test/platform/dev_hook.d \
	out/obj/asan-unit/platform/dev_hook.d out/obj/tsan/platform/dev_hook.d \
	out/obj/test/platform/fbdev_main.d out/obj/test/tests/fbdev_lock_stubs.d \
	out/obj/asan-unit/platform/fbdev_main.d out/obj/asan-unit/tests/fbdev_lock_stubs.d \
	out/obj/tsan/platform/fbdev_main.d out/obj/tsan/tests/fbdev_lock_stubs.d
