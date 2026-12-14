#--------------------------------------------------------------------------------- 
# Ultrahand Library Configuration
# Auto-detects libultrahand directory location
#--------------------------------------------------------------------------------- 

# Assume TOPDIR is the root project directory where you run make
TOPDIR ?= $(CURDIR)

# Get the absolute path of this .mk file directory
ULTRA_ABS := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))

# Convert absolute path to relative path from TOPDIR
ULTRA_DIR := $(subst $(TOPDIR)/,,$(ULTRA_ABS))

# If ULTRA_DIR equals ULTRA_ABS, then ULTRA_ABS is outside TOPDIR,
# fallback to just ULTRA_ABS (rare case)
ifeq ($(ULTRA_DIR),$(ULTRA_ABS))
  ULTRA_DIR := $(ULTRA_ABS)
endif


# Signature appended to the .ovl: ULTR2 for Switch 2 builds (make ounce), ULTR for Switch 1.
# Use it in the .ovl rule: @printf '$(ULTRA_SIGNATURE)' >> $@
ifeq ($(SWITCH2),1)
ULTRA_SIGNATURE := ULTR2
else
ULTRA_SIGNATURE := ULTR
endif

# Now add folder paths relative to TOPDIR (or absolute if fallback)
SOURCES += \
  $(ULTRA_DIR)/common \
  $(ULTRA_DIR)/libultra/source \
  $(ULTRA_DIR)/libtesla/source

INCLUDES += \
  $(ULTRA_DIR)/common \
  $(ULTRA_DIR)/libultra/include \
  $(ULTRA_DIR)/libtesla/include
