#---------------------------------------------------------------------------------
# Ultrahand Library Switch 2 Settings
#
# Switch 2 build settings for a libultrahand overlay. Include it after ARCH,
# CFLAGS, CXXFLAGS, ASFLAGS, LDFLAGS and LIBS are set (just before LIBDIRS in a
# standard overlay Makefile):
#
#   include ${TOPDIR}/lib/libultrahand/ultrahand_switch2.mk
#
# It does nothing unless the build is for Switch 2 (make ounce, with
# ultrahand_rules.mk at the top), so the Switch 1 build is unchanged. Then it:
# - swaps the Switch 1 CPU flags (ARCH) for the Switch 2's, wherever ARCH was used;
# - links libounce's specs in place of libnx's;
# - links libounce_core (libounce without mimalloc, whose fixed costs do not fit an
#   overlay's heap) and libm in place of -lnx;
# - turns on libtesla's VI2 backend (ULTRAHAND_OUNCE_BACKEND).
#
# Optional, in the Makefile (inside ifeq ($(SWITCH2),1) ... endif, or always):
#   CFLAGS += -DULTRAHAND_NO_CURL=1             an overlay that downloads nothing:
#                                               no curl/mbedtls (drop them from LIBS too)
#   CFLAGS += -DULTRAHAND_OUNCE_MIN_HEAP_MB=10  features as with at least this heap
#
# Debugging only: make ounce VI_LOGGING=1 builds in the VI2 log (sdmc:/kaihen/vi2.log),
# its statistics and config.ini's ounce_hid_probe. Without it (release builds) none of
# that is compiled. Run make clean when switching, as the objects do not track it.
#---------------------------------------------------------------------------------
ifeq ($(SWITCH2),1)

ifeq ($(strip $(SWITCH2_CPU)),)
$(error "SWITCH2=1 needs $(DEVKITPRO)/libounce/switch2_rules: include ultrahand_rules.mk at the top of the Makefile in place of switch_rules")
endif

ULTRA_SWITCH1_ARCH := $(ARCH)
ARCH := $(SWITCH2_CPU) -mtp=soft -fPIE

ULTRA_SWITCH2_DEFINES := -DULTRAHAND_OUNCE_BACKEND=1
ifeq ($(VI_LOGGING),1)
ULTRA_SWITCH2_DEFINES += -DVI_LOGGING=1
endif

CFLAGS   := $(subst $(ULTRA_SWITCH1_ARCH),$(ARCH),$(CFLAGS)) $(ULTRA_SWITCH2_DEFINES)
CXXFLAGS := $(subst $(ULTRA_SWITCH1_ARCH),$(ARCH),$(CXXFLAGS)) $(ULTRA_SWITCH2_DEFINES)
ASFLAGS  := $(subst $(ULTRA_SWITCH1_ARCH),$(ARCH),$(ASFLAGS))
# (kept recursive, so the template's -Wl,-Map,$(notdir $*.map) still names the map per target)
$(eval LDFLAGS = $$(subst $$(DEVKITPRO)/libnx/switch.specs,$$(LIBNX)/switch.specs,$$(subst $$(ULTRA_SWITCH1_ARCH),$$(ARCH),$(value LDFLAGS))))

ifneq ($(filter -lnx,$(LIBS)),)
LIBS := $(patsubst -lnx,-lounce_core -lm,$(LIBS))
else
LIBS += -lounce_core -lm
endif

endif
