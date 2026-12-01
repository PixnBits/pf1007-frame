#ifndef PF1007_EMMC_ENV_FLAGS_H
#define PF1007_EMMC_ENV_FLAGS_H
/*
 * eMMC-only. Applied with KCFLAGS -include on the eMMC make, not the SD make.
 * CONFIG_ENV_WRITEABLE_LIST: stored MMC import uses H_EXTERNAL and is
 * rejected unless ENV_FLAGS_VARACCESS_WRITEABLE (env/flags.c). CLI setenv
 * is H_INTERACTIVE and still works for names that are not in this list.
 * Type s (string) with access w (writeable). Do not list bootcmd, preboot,
 * bootlimit, altbootcmd, or pf_try.
 */
#define CFG_ENV_FLAGS_LIST_STATIC \
	"boot_slot:sw,bootcount:sw,upgrade_available:sw,rollback:sw"
#endif
