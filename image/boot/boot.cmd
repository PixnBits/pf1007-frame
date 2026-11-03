# PF1007 standalone SD boot (distro_bootcmd finds /boot.scr on the bootable partition p1 of mmc0 = SD). Falls back to /uInitrd.prev if /uInitrd won't load.
# Same kernel/DTB/addresses as the FEL AM4 runs; 4 CPUs (no maxcpus), governor set to performance by /init.
gpio set PH0
setenv fdt_high 0xffffffff
setenv initrd_high 0xffffffff
load ${devtype} ${devnum}:${distro_bootpart} 0x42000000 /zImage
load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-blindAM.dtb
if load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd; then echo uInitrd; else load ${devtype} ${devnum}:${distro_bootpart} 0x43300000 /uInitrd.prev; fi
setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone
bootz 0x42000000 0x43300000 0x43000000
