#---------------------------------------------------------------------------------
# Ultrahand Library Build Rules (Switch 1 / Switch 2)
#
# devkitPro's rules for the console being built for. Include it in place of
# $(DEVKITPRO)/libnx/switch_rules, at the top of the Makefile:
#
#   include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk
#
# make            Switch 1 (libnx): exactly as $(DEVKITPRO)/libnx/switch_rules
# make SWITCH2=1  Switch 2 (libounce, loaded by kaiHEN's nx-ovlloader)
#
# Pair it with ultrahand_switch2.mk (see there).
#---------------------------------------------------------------------------------
ifeq ($(SWITCH2),1)
include $(DEVKITPRO)/libounce/switch2_rules
else
include $(DEVKITPRO)/libnx/switch_rules
endif
