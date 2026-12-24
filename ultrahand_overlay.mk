#---------------------------------------------------------------------------------
# Ultrahand Library Overlay Build
#
# The build of a libultrahand overlay (.ovl) and its make targets. Include it at the
# end of the Makefile, after LIBDIRS (in place of the devkitPro template's "no real
# need to edit anything past this point" part):
#
#   include ${TOPDIR}/lib/libultrahand/ultrahand_overlay.mk
#
#   make / make nx      the Switch 1 overlay, laid out in out/ as it goes on the SD card
#   make ounce          the Switch 2 overlay, laid out in out/
#   make dist           out/ zipped as <TARGET>-nx.zip (make ounce dist: <TARGET>-ounce.zip)
#   make sdout          the same as make dist
#   make clean          both consoles (make nx clean / make ounce clean: just that one)
#
# The consoles build in their own folders (build, build_switch2) but write the same
# file names, so build one console at a time.
#
# Optional, in the Makefile before the include:
#   OUT_EXTRA       := config       files or folders copied into out/ as they are
#   OUT_FILES       := lang/*.json:config/tetris/lang    files copied into a folder of out/
#                                  (one file can be renamed: a-2x.rgba:config/x:a.rgba)
#   EXCLUDE_SOURCES := a.c b.cpp    source files left out of the build (by file name)
#---------------------------------------------------------------------------------
ULTRA_BUILD_BASE := $(patsubst %_switch2,%,$(BUILD))
ifeq ($(SWITCH2),1)
BUILD := $(ULTRA_BUILD_BASE)_switch2
else
BUILD := $(ULTRA_BUILD_BASE)
endif

ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(filter-out $(EXCLUDE_SOURCES),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))))
CPPFILES	:=	$(filter-out $(EXCLUDE_SOURCES),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp))))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
	export LD	:=	$(CC)
else
	export LD	:=	$(CXX)
endif

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.jpg)
	ifneq (,$(findstring $(TARGET).jpg,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).jpg
	else
		ifneq (,$(findstring icon.jpg,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.jpg
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
	export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
	export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

ifneq ($(APP_TITLEID),)
	export NACPFLAGS += --titleid=$(APP_TITLEID)
endif

ifneq ($(ROMFS),)
	export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)
endif

ULTRA_CONSOLE  := $(if $(filter 1,$(SWITCH2)),ounce,nx)
ULTRA_DIST_ZIP := $(TARGET)-$(ULTRA_CONSOLE).zip

.PHONY: $(BUILD) all ovl clean dist sdout nx ounce

#---------------------------------------------------------------------------------
all: $(BUILD)
	@rm -rf out/
	@mkdir -p out/switch/.overlays
	@cp $(CURDIR)/$(TARGET).ovl out/switch/.overlays/$(TARGET).ovl
	$(if $(strip $(OUT_EXTRA)),@cp -a $(addprefix $(CURDIR)/,$(OUT_EXTRA)) out/)
	$(if $(strip $(OUT_FILES)),@set -e; for f in $(foreach f,$(OUT_FILES),"$(f)"); do \
		to="$${f#*:}"; dir="$${to%%:*}"; name="$${to#"$$dir"}"; \
		mkdir -p "out/$$dir"; cp $${f%%:*} "out/$$dir/$${name#:}"; done)
	@echo "built ... out/ ($(if $(filter 1,$(SWITCH2)),Switch 2,Switch 1))"

# ovl: the .ovl alone, without out/, for a project that lays out its own (sys-tune)
ovl: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
# nx / ounce: build for that console. Next to dist, sdout or clean they only pick the
# console (see ultrahand_rules.mk), so make ounce clean cleans without building first.
#---------------------------------------------------------------------------------
nx ounce: $(if $(filter-out nx ounce,$(MAKECMDGOALS)),,all)
	@:

#---------------------------------------------------------------------------------
dist: all
	@echo making dist ...
	@rm -f $(ULTRA_DIST_ZIP)
	@cd out; zip -r -q -X ../$(ULTRA_DIST_ZIP) ./* -x "*.DS_Store" -x "__MACOSX" -x "._*"; cd ../
	@echo "built ... $(ULTRA_DIST_ZIP)"

sdout: dist

#---------------------------------------------------------------------------------
clean:
	@echo "clean ... $(TARGET)"
ifeq ($(filter nx ounce,$(MAKECMDGOALS)),)
	@rm -fr $(ULTRA_BUILD_BASE) $(ULTRA_BUILD_BASE)_switch2
	@rm -f $(TARGET)-nx.zip $(TARGET)-ounce.zip
else
	@rm -fr $(BUILD)
	@rm -f $(ULTRA_DIST_ZIP)
endif
	@rm -f $(TARGET).ovl $(TARGET).nro $(TARGET).nacp $(TARGET).elf
	@rm -rf out/

#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
all	:	$(OUTPUT).ovl

$(OUTPUT).ovl	:	$(OUTPUT).elf $(OUTPUT).nacp
	@elf2nro $< $@ $(NROFLAGS)
	@echo "built ... $(notdir $(OUTPUT).ovl)"
	@printf '$(ULTRA_SIGNATURE)' >> $@
	@printf "Ultrahand signature ($(ULTRA_SIGNATURE)) has been added.\n"

$(OUTPUT).elf	:	$(OFILES)

$(OFILES_SRC)	:	$(HFILES_BIN)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
