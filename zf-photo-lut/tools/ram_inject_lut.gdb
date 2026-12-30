# Optional fallback: if QEMU SD/microSD read hits a virtual-controller model limit,
# stage a pre-verified Z8Cube + zeroed 4 MiB cache directly into guest RAM via GDB
# before shutter release and publish through ZfLutState.ctl (same z8_ctl_publish semantics).
#
# Staging window in spare image DRAM (well clear of observed 0x8afb..0x8ff2 buffers):
#   Cube  (217,196 B): 0x890000000
#   Cache (4 MiB):     0x890040000..0x890440000
set pagination off
set confirm off
target remote @GDB_SOCK@
restore @CUBE_BIN@ binary 0x890000000
restore @ZERO_CACHE_BIN@ binary 0x890040000
# Publish into ZfLutState at 0xa02816400:
#   +0x10 rw_lock=0, +0x14 active=1, +0x18 generation=1, +0x20 table=0x890000000, +0x28 cache=0x890040000
set *(unsigned int*)0xa02816410 = 0
set *(unsigned int*)0xa02816418 = 1
set *(unsigned long*)0xa02816420 = 0x890000000
set *(unsigned long*)0xa02816428 = 0x890040000
set *(unsigned int*)0xa02816414 = 1
printf "STAGED_LUT table=0x%lx cache=0x%lx active=%u grid=%u\n", *(unsigned long*)0xa02816420, *(unsigned long*)0xa02816428, *(unsigned int*)0xa02816414, *(unsigned int*)0x890000000
detach
quit
