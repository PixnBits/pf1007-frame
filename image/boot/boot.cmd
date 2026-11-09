# PF1007 standalone SD boot. First-boot state lives in p1/firstboot/.
# File presence uses load (U-Boot CMD_TEST with fs support is unverified).
# installer-ro stays for the whole lifetime of firstboot/.present.
# firmware.done does not select the DTB or the bootargs.
gpio set PH0
setenv fdt_high 0xffffffff
setenv initrd_high 0xffffffff
load ${devtype} ${devnum}:${distro_bootpart} 0x42000000 /zImage
# mutation-anchor: boot-cmd-firstboot
if load ${devtype} ${devnum}:${distro_bootpart} 0x45000000 /firstboot/.present; then
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-installer-ro.dtb
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_firstboot=auto
else
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-blindAM.dtb
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone
fi
# mutation-anchor: boot-cmd-firstboot-end
if load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd; then echo uInitrd; else load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd.prev; fi
bootz 0x42000000 0x43300000 0x43000000
