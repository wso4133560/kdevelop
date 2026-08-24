##
## ifft-style CK803 project makefile for RRISE
##

ProjectName := %{APPNAMELC}
IntermediateDirectory := Obj
ListDirectory := Lst
OutputFile := $(ProjectName)
ObjectsFileList := %{APPNAMELC}.txt

ifndef RRISE_TOOLKIT_ROOT
$(error RRISE_TOOLKIT_ROOT is not set; build through Makefile or utilities/kdevelop/build_csky_target.cmd)
endif

HELLOWORLD_SUPPORT_ROOT := $(RRISE_TOOLKIT_ROOT)/verify/helloworld
SUPPORT_ROOT := $(HELLOWORLD_SUPPORT_ROOT)/platform/ck803
RPU_SUPPORT_ROOT := $(HELLOWORLD_SUPPORT_ROOT)/platform/rpu

RRISE_TOOL_PREFIX ?= riscv-elfabiv2
CC := $(RRISE_TOOL_PREFIX)-gcc
AS := $(RRISE_TOOL_PREFIX)-gcc
AR := $(RRISE_TOOL_PREFIX)-ar
OBJDUMP := $(RRISE_TOOL_PREFIX)-objdump
OBJCOPY := $(RRISE_TOOL_PREFIX)-objcopy
SIZE := $(RRISE_TOOL_PREFIX)-size
CHECKSUM := crc32

CFLAGS := -mcpu=e803 -O0 -g -ffunction-sections -fdata-sections
ASFLAGS := -mcpu=e803 -Wa,--gdwarf2
LDFLAGS := -mcpu=e803 -nostartfiles -Wl,--gc-sections -Tlnk/linker.ld -Wl,-zmax-page-size=1024
INCLUDES := -I. -Iinclude -Ilnk -Isrc \
	-I"$(SUPPORT_ROOT)/board/smartl_803_evb/include" \
	-I"$(SUPPORT_ROOT)/csi_core/include" \
	-I"$(SUPPORT_ROOT)/csi_driver/include" \
	-I"$(SUPPORT_ROOT)/csi_driver/smartl/include" \
	-I"$(SUPPORT_ROOT)/libs/include" \
	-I"$(RPU_SUPPORT_ROOT)/include"
LIBPATHS := -L"$(HELLOWORLD_SUPPORT_ROOT)/lib"
LIBS := -lth01A

OBJECTS := \
	$(IntermediateDirectory)/lnk_crt0.o \
	$(IntermediateDirectory)/__rt_entry.o \
	$(IntermediateDirectory)/%{APPNAMELC}_main.o

.PHONY: all clean

all: $(IntermediateDirectory)/$(OutputFile).elf $(IntermediateDirectory)/$(OutputFile).ihex $(ListDirectory)/$(OutputFile).asm
	@echo size of target:
	@$(SIZE) $(IntermediateDirectory)/$(OutputFile).elf
	@echo -n checksum value of target:
	@$(CHECKSUM) $(IntermediateDirectory)/$(OutputFile).elf
	@cmd //c %{APPNAMELC}.modify.bat $(IntermediateDirectory) $(OutputFile).elf

$(IntermediateDirectory)/$(OutputFile).elf: $(OBJECTS) %{APPNAMELC}.txt
	$(CC) -o $@ $(LDFLAGS) @$(ObjectsFileList) $(LIBPATHS) $(LIBS)

$(IntermediateDirectory)/$(OutputFile).ihex: $(IntermediateDirectory)/$(OutputFile).elf
	$(OBJCOPY) -O ihex $< $@

$(ListDirectory)/$(OutputFile).asm: $(IntermediateDirectory)/$(OutputFile).elf
	$(OBJDUMP) -S $< > $@

$(IntermediateDirectory)/lnk_crt0.o: lnk/crt0.S | $(IntermediateDirectory)
	$(AS) -c $< $(ASFLAGS) $(INCLUDES) -o $@

$(IntermediateDirectory)/__rt_entry.o: __rt_entry.S | $(IntermediateDirectory)
	$(AS) -c $< $(ASFLAGS) $(INCLUDES) -o $@

$(IntermediateDirectory)/%{APPNAMELC}_main.o: src/TC_adda_%{APPNAMELC}/c/main.c | $(IntermediateDirectory)
	$(CC) -c $< $(CFLAGS) $(INCLUDES) -o $@

$(IntermediateDirectory):
	mkdir -p $(IntermediateDirectory)

$(ListDirectory):
	mkdir -p $(ListDirectory)

clean:
	rm -rf $(IntermediateDirectory) $(ListDirectory)
