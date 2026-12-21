#ifndef PF1007_SD_ENV_FLAGS_H
#define PF1007_SD_ENV_FLAGS_H
/*
 * SD-only. Applied with KCFLAGS -include on the SD make, not the eMMC make.
 * CONFIG_ENV_WRITEABLE_LIST: stored FAT import uses H_EXTERNAL and is
 * rejected unless ENV_FLAGS_VARACCESS_WRITEABLE. ENV_APPEND keeps the
 * compiled-in default. CLI setenv is H_INTERACTIVE.
 * pf_emmc_boot0:sw is the only stored name. Linux stores that name with value 1.
 * boot.cmd reads it and, after a successful one-shot, deletes it and
 * saveenv. Do not list bootcmd, preboot, bootargs, boot_targets,
 * bootlimit, altbootcmd, pf_try, or the boot.cmd setexpr scratch names.
 * pf_emmc_boot0_request is a shell function, not an environment name.
 */
#define CFG_ENV_FLAGS_LIST_STATIC "pf_emmc_boot0:sw"
#endif
