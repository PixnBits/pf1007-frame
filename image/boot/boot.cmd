# PF1007 standalone SD boot. First-boot state lives in p1/firstboot/.
# File presence uses load (U-Boot CMD_TEST with fs support is unverified).
# installer-ro stays for the whole lifetime of firstboot/.present.
# firmware.done does not select the DTB or the bootargs.
# pf_emmc_boot0: one-shot hardware boot0 write. Linux never writes boot0.
# FAT env is uboot.env on mmc :4 (partition 4, PFREPORT). saveenv writes it.
# boot-emmc.cmd does not contain this mode.
# Size, a zeroed rounded buffer, the load, and the raw boot0.sha256
# digest must succeed before mmc dev. Each mmc step must succeed before
# the next one. A failed dev does not write. Compare must succeed before
# clearing the flag. A hash miss does not clear pf_emmc_boot0. Failure
# continues SD boot.
# Digest bytes sit at 0x41000000 and the checksum file at 0x41100000, below
# the 1 MiB boot0 buffers at 0x42000000, 0x43000000, and 0x44000000.
# setexpr literals are hexadecimal (200=512, 1ff=511, 100001=1MiB+1).
# The write length is ceil(filesize/512). mw.b zeros that many bytes
# before the load, so the tail of the last sector is defined.
if test "${pf_emmc_boot0}" = 1; then
  if size ${devtype} ${devnum}:${distro_bootpart} /install/boot0.bin; then
    setexpr pf_emmc_boot0_pad ${filesize} + 1ff
    setexpr pf_emmc_boot0_expect ${pf_emmc_boot0_pad} / 200
    setexpr pf_emmc_boot0_bytes ${pf_emmc_boot0_expect} * 200
    setexpr pf_emmc_boot0_over ${filesize} / 100001
    if test ${filesize} -gt 0; then
      if test ${pf_emmc_boot0_over} -eq 0; then
        mw.b 0x42000000 0 ${pf_emmc_boot0_bytes}
        if load ${devtype} ${devnum}:${distro_bootpart} 0x42000000 /install/boot0.bin; then
          if test -z "${pf_emmc_boot0_blocks}"; then
            setexpr pf_emmc_boot0_blocks ${pf_emmc_boot0_expect} + 0
          fi
          if test "${pf_emmc_boot0_blocks}" = "${pf_emmc_boot0_expect}"; then
            if hash sha256 0x42000000 ${filesize} *0x41000000; then
              if load ${devtype} ${devnum}:${distro_bootpart} 0x41100000 /install/boot0.sha256; then
                if test ${filesize} = 20; then
                  if cmp.b 0x41000000 0x41100000 20; then
                    if mmc dev 1 1; then
                      if mmc write 0x42000000 0 ${pf_emmc_boot0_blocks}; then
                        if mmc read 0x43000000 0 ${pf_emmc_boot0_blocks}; then
                          if load ${devtype} ${devnum}:${distro_bootpart} 0x44000000 /install/boot0.bin; then
                            if cmp.b 0x43000000 0x44000000 ${filesize}; then
                              setenv pf_emmc_boot0
                              saveenv
                            fi
                          fi
                        fi
                      fi
                    fi
                  fi
                fi
              fi
            fi
          fi
        fi
      fi
    fi
  fi
fi
gpio set PH0
setenv fdt_high 0xffffffff
setenv initrd_high 0xffffffff
load ${devtype} ${devnum}:${distro_bootpart} 0x42000000 /zImage
# mutation-anchor: boot-cmd-firstboot
if load ${devtype} ${devnum}:${distro_bootpart} 0x45000000 /firstboot/.present; then
# mutation-anchor: boot-cmd-dtb
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-installer-ro.dtb
# mutation-anchor: boot-cmd-dtb-end
# pf_uboot_bootdev is mmc_bootdev. U-Boot misc_init_r sets it from the
# BROM boot header in SRAM. A stored environment cannot set it: only
# the one-shot name may be imported.
# pf_uboot_script is the distro boot script device (devtype and devnum).
# U-Boot writes no environment for this.
# mutation-anchor: boot-cmd-bootdev
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_firstboot=auto pf_uboot_bootdev=${mmc_bootdev} pf_uboot_script=${devtype}:${devnum}
# mutation-anchor: boot-cmd-bootdev-end
else
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-blindAM.dtb
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone
fi
# mutation-anchor: boot-cmd-firstboot-end
if load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd; then echo uInitrd; else load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd.prev; fi
bootz 0x42000000 0x43300000 0x43000000
