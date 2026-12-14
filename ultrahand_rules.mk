#---------------------------------------------------------------------------------
# Ultrahand Library Build Rules (Switch 1 / Switch 2)
#
# devkitPro's rules for the console being built for, picked from the make goals.
# Include it in place of $(DEVKITPRO)/libnx/switch_rules, at the top of the Makefile:
#
#   include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk
#
#   make / make nx      Switch 1 (libnx)
#   make ounce          Switch 2 (libounce, loaded by kaiHEN's nx-ovlloader)
#
# nx and ounce go with any other goal (make ounce sdout, make ounce clean).
# SWITCH2=0 / SWITCH2=1 pick the console as well.
#
# Pair it with ultrahand_switch2.mk and ultrahand_overlay.mk (see there).
#---------------------------------------------------------------------------------
ifneq ($(filter nx,$(MAKECMDGOALS)),)
ifneq ($(filter ounce,$(MAKECMDGOALS)),)
$(error make nx or make ounce, not both: they build to the same file names)
endif
SWITCH2 := 0
else ifneq ($(filter ounce,$(MAKECMDGOALS)),)
SWITCH2 := 1
endif
SWITCH2 ?= 0
export SWITCH2

ifeq ($(SWITCH2),1)
include $(DEVKITPRO)/libounce/switch2_rules
else
include $(DEVKITPRO)/libnx/switch_rules
endif

# Logical CPUs: the job count, and for LTO partitions (-flto=$(ULTRA_NPROC))
ULTRA_NPROC := $(strip $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || \
                               nproc 2>/dev/null || \
                               sysctl -n hw.ncpu 2>/dev/null || \
                               echo 1))
ifeq ($(ULTRA_NPROC),)
ULTRA_NPROC := 1
endif

# All cores unless -j was given. Set once, at the top level, so the build folder's
# make shares its jobs.
ifeq ($(MAKELEVEL),0)
ifeq (,$(filter -j -j%,$(MAKEFLAGS)))
MAKEFLAGS += -j$(ULTRA_NPROC)
endif
endif
