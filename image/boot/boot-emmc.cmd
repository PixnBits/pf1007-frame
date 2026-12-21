# PF1007 eMMC slot boot. image/boot/boot.cmd is the SD script and is not this file.
# pf_emmc_boot0 one-shot lives on the SD script image/boot/boot.cmd.
# This file does not write hardware boot0.
# Counting runs only while upgrade_available=1. CONFIG_BOOTCOUNT_LIMIT must stay
# off in the eMMC U-Boot, or the same boot is counted twice.
# No gpio command: the slot contract does not use PH0, and the host test has no gpio.
if test "${boot_slot}" = a; then
  setenv boot_slot a
elif test "${boot_slot}" = b; then
  setenv boot_slot b
else
  setenv boot_slot a
fi
if test -z "${bootcount}"; then
  setenv bootcount 0
fi
if test "${upgrade_available}" = 1; then
  setenv upgrade_available 1
else
  setenv upgrade_available 0
fi
setenv bootlimit 3
if test "${upgrade_available}" = 1; then
  setexpr bootcount ${bootcount} + 1
  saveenv
fi
# mutation-anchor: boot-rollback
setenv altbootcmd 'if test ${boot_slot} = b; then setenv boot_slot a; else setenv boot_slot b; fi; setenv upgrade_available 0; setenv bootcount 0; setenv rollback 1; setenv altbootcmd; saveenv'
if test "${upgrade_available}" = 1; then
  if itest ${bootcount} -gt ${bootlimit}; then
    run altbootcmd
    setenv altbootcmd 'if test ${boot_slot} = b; then setenv boot_slot a; else setenv boot_slot b; fi; setenv upgrade_available 0; setenv bootcount 0; setenv rollback 1; setenv altbootcmd; saveenv'
  fi
fi
# mutation-anchor: boot-rollback-end
# mutation-anchor: boot-slot-select
setenv pf_try ${upgrade_available}
if load ${devtype} ${devnum}:${distro_bootpart} 0x41000000 /slot-${boot_slot}/COMPLETE; then
  setenv pf_try ${upgrade_available}
else
  if test "${boot_slot}" = a; then
    setenv boot_slot b
  else
    setenv boot_slot a
  fi
  setenv pf_try fallback
fi
# mutation-anchor: boot-slot-select-end
setenv fdt_high 0xffffffff
setenv initrd_high 0xffffffff
load ${devtype} ${devnum}:${distro_bootpart} 0x42000000 /slot-${boot_slot}/zImage
load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /slot-${boot_slot}/sun8i-a33-pf1007-emmc.dtb
load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /slot-${boot_slot}/uInitrd
if test "${rollback}" = 1; then
  setenv bootargs "loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone pf_boot=mmc2 pf_slot=${boot_slot} pf_try=${pf_try} pf_rollback=1"
else
  setenv bootargs "loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone pf_boot=mmc2 pf_slot=${boot_slot} pf_try=${pf_try}"
fi
bootz 0x42000000 0x43300000 0x43000000
