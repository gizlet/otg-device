H2_JIELI_LAYOUT_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
H2_JIELI_BOARD_ROOT := $(abspath $(H2_JIELI_LAYOUT_ROOT)/../..)
H2_JIELI_SDRAM_ENABLE := 1

H2_JIELI_BOARD_DEFINES := \
	-DCONFIG_USB_ENABLE=1 \
	-DCONFIG_NET_ENABLE=1 \
	-DCONFIG_WIFI_ENABLE=1 \
	-DCONFIG_BT_ENABLE=1 \
	-DCONFIG_BTCTRLER_TASK_DEL_ENABLE \
	-DCONFIG_LMP_CONN_SUSPEND_ENABLE \
	-DCONFIG_LMP_REFRESH_ENCRYPTION_KEY_ENABLE \
	-DCONFIG_DOUBLE_BANK_ENABLE=0 \
	-DCONFIG_AUDIO_ENABLE=1 \
	-DCONFIG_PCM_ENC_ENABLE=1 \
	-DJL_LWIP=1

H2_JIELI_BOARD_LIBS := \
	cpu/wl82/liba/audio_server.a \
	cpu/wl82/liba/wl_rf_common.a \
	cpu/wl82/liba/btctrler.a \
	cpu/wl82/liba/crypto_toolbox_Osize.a \
	cpu/wl82/liba/lib_ccm_aes.a \
	cpu/wl82/liba/media_app.a \
	cpu/wl82/liba/libjlsp.a \
	cpu/wl82/liba/libaec.a \
	cpu/wl82/liba/libdns.a \
	cpu/wl82/liba/hsm.a \
	cpu/wl82/liba/wpasupplicant.a \
	cpu/wl82/liba/wl_wifi.a \
	cpu/wl82/liba/lwip_2_2_0.a

H2_JIELI_BOARD_INCLUDES := \
	-I$(H2_JIELI_BOARD_ROOT)/include \
	-Iapps/common \
	-Iapps/common/include \
	-Iapps/common/config/include \
	-Iapps/common/usb \
	-Iapps/common/usb/include \
	-Iapps/common/usb/include/host \
	-Iapps/common/usb/device \
	-Iapps/common/net \
	-Iinclude_lib/net \
	-Iinclude_lib/net/hostapdandwpa_supplicant \
	-Iinclude_lib/net/lwip_2_2_0/lwip/src/include \
	-Iinclude_lib/net/lwip_2_2_0/lwip/src/include/lwip \
	-Iinclude_lib/net/lwip_2_2_0/lwip/port

H2_JIELI_BOARD_C_SRC_FILES := \
	apps/common/config/log_config/app_config.c \
	apps/common/audio_music/audio_config.c \
	apps/common/net/assign_macaddr.c \
	apps/common/net/platform_cfg.c \
	apps/common/net/wifi_conf.c \
	apps/common/usb/usb_config.c \
	apps/common/usb/usb_epbuf_manager.c

# Standalone WL82 native SDK build for ac7912_dongle.
TOOL_DIR := /opt/jieli/pi32v2/bin
CC    := clang
CXX   := clang
LD    := lto-wrapper
AR    := lto-ar
MKDIR := mkdir -p
RM    := rm -rf
export OBJDUMP := $(TOOL_DIR)/objdump
export OBJCOPY := $(TOOL_DIR)/objcopy
export OBJSIZEDUMP := $(TOOL_DIR)/objsizedump

SYS_LIB_DIR := $(TOOL_DIR)/../lib/r3
SYS_INC_DIR := $(TOOL_DIR)/../include
EXT_CFLAGS  := -D__SHELL__
export PATH:=$(TOOL_DIR):$(PATH)

FIXBAT          := touch
POST_SCRIPT     := cpu/wl82/tools/download.sh
RUN_POST_SCRIPT := bash $(POST_SCRIPT)

CC  := $(TOOL_DIR)/$(CC)
CXX := $(TOOL_DIR)/$(CXX)
LD  := $(TOOL_DIR)/$(LD)
AR  := $(TOOL_DIR)/$(AR)

OUT_ELF   := cpu/wl82/tools/sdk.elf
OBJ_FILE  := $(OUT_ELF).objs.txt
BUILD_DIR := objs
ROOT_PREFIX :=

CFLAGS := \
	-target pi32v2 \
	-integrated-as \
	-mcpu=r3 \
	-mfprev1 \
	-Wuninitialized \
	-Wno-invalid-noreturn \
	-fno-common \
	-integrated-as \
	-Oz \
	-g \
	-flto \
	-fallow-pointer-null \
	-fprefer-gnu-section \
	-femulated-tls \
	-Wno-shift-negative-value \
	-Wframe-larger-than=2560 \
	-mllvm -pi32v2-large-program=true \
	-fms-extensions \
	-w \
	-fno-unwind-tables \
	-ffunction-sections \
	-fdata-sections \
	-fmessage-length=0

CXXFLAGS := \
	-std=gnu++14 \
	-fno-exceptions \
	-fno-rtti

DEFINES := \
	-DSUPPORT_MS_EXTENSIONS \
	-DCONFIG_RELEASE_ENABLE \
	-DCONFIG_CPU_WL82 \
	-DCONFIG_FREE_RTOS_ENABLE \
	-DCONFIG_THREAD_ENABLE \
	-DCONFIG_AUDIO_ONCHIP \
	-D__GCC_PI32V2__ \
	-DCONFIG_NEW_ECC_ENABLE \
	-DCONFIG_EQ_SUPPORT_ASYNC \
	-DEQ_CORE_V1 \
	-DCONFIG_SFC_ENABLE \
	-DEVENT_HANDLER_NUM_CONFIG=2 \
	-DEVENT_TOUCH_ENABLE_CONFIG=0 \
	-DEVENT_POOL_SIZE_CONFIG=256 \
	-DCONFIG_EVENT_KEY_MAP_ENABLE=0 \
	-DTIMER_POOL_NUM_CONFIG=15 \
	-DAPP_ASYNC_POOL_NUM_CONFIG=0 \
	-DVFS_ENABLE=1 \
	-DUSE_SDFILE_NEW=1 \
	-DSDFILE_STORAGE=1 \
	-DVFS_FILE_POOL_NUM_CONFIG=8 \
	-DVM_MAX_PAGE_ALIGN_SIZE_CONFIG=64*1024 \
	-DVM_MAX_SECTOR_ALIGN_SIZE_CONFIG=64*1024 \
	-DVM_ITEM_MAX_NUM=256 \
	-DCONFIG_UPDATA_ENABLE \
	-DCONFIG_OTA_UPDATA_ENABLE \
	-DCONFIG_ITEM_FORMAT_VM \
	-D_XOPEN_SOURCE=700 \
	-D_GNU_SOURCE \
	-D__ELF__

ifeq ($(H2_JIELI_SDRAM_ENABLE),1)
DEFINES += -DH2_JIELI_SDRAM_ENABLE=1
else
DEFINES += -DCONFIG_NO_SDRAM_ENABLE
endif

DEFINES += $(EXT_CFLAGS)
DEFINES += $(H2_JIELI_BOARD_DEFINES)

INCLUDES := \
	-Iinclude_lib/c++ \
	-Iinclude_lib/c++/include \
	-Iinclude_lib/newlib/include \
	-Iinclude_lib/c++/simple_pthread \
	-Iinclude_lib \
	-Iinclude_lib/driver \
	-Iinclude_lib/driver/device \
	-Iinclude_lib/driver/cpu/wl82 \
	-Iinclude_lib/system \
	-Iinclude_lib/system/generic \
	-Iinclude_lib/btctrler \
	-Iinclude_lib/btctrler/port/wl82 \
	-Iinclude_lib/update \
	-Iinclude_lib/btstack/third_party/common \
	-Iinclude_lib/btstack/third_party/rcsp \
	-Iinclude_lib/utils \
	-Iinclude_lib/utils/syscfg \
	-Iinclude_lib/utils/event \
	-Iinclude_lib/media \
	-Iinclude_lib/media/cpu/wl82 \
	-Iapps \
	-Iinclude_lib/system/os \
	$(H2_JIELI_BOARD_INCLUDES)

c_SRC_FILES := \
	apps/common/c++/cpp_run_init.c \
	apps/common/config/log_config/lib_driver_config.c \
	apps/common/config/log_config/lib_system_config.c \
	apps/common/config/log_config/lib_update_config.c \
	apps/common/config/user_cfg.c \
	apps/common/debug/debug.c \
	apps/common/debug/debug_user.c \
	apps/common/system/init.c \
	apps/common/system/system_reset_reason.c \
	apps/common/system/version.c \
	apps/common/update/update.c \
	cpu/wl82/debug.c \
	cpu/wl82/iic.c \
	cpu/wl82/key/adc_api.c \
	cpu/wl82/port_waked_up.c \
	cpu/wl82/setup.c \
	$(H2_JIELI_BOARD_C_SRC_FILES)

S_SRC_FILES := \
	include_lib/btctrler/version.z.S \
	include_lib/driver/version.z.S \
	include_lib/media/version.z.S \
	include_lib/net/version.z.S \
	include_lib/server/version.z.S \
	include_lib/system/version.z.S \
	include_lib/update/version.z.S \
	include_lib/utils/version.z.S \
	lib/net/version.z.S \
	lib/server/version.z.S \
	lib/utils/version.z.S

s_SRC_FILES :=

cpp_SRC_FILES := \
	apps/common/c++/cxx_runtime.cpp

cc_SRC_FILES :=
cxx_SRC_FILES :=

LFLAGS := \
	--plugin-opt=-pi32v2-always-use-itblock=false \
	--plugin-opt=-enable-ipra=true \
	--plugin-opt=-pi32v2-merge-max-offset=4096 \
	--plugin-opt=-pi32v2-enable-simd=true \
	--plugin-opt=mcpu=r3 \
	--plugin-opt=-global-merge-on-const \
	--plugin-opt=-inline-threshold=5 \
	--plugin-opt=-inline-max-allocated-size=32 \
	--plugin-opt=-inline-normal-into-special-section=true \
	--plugin-opt=-dont-used-symbol-list=malloc,free,sprintf,printf,puts,putchar \
	--plugin-opt=save-temps \
	--plugin-opt=-pi32v2-enable-rep-memop \
	--plugin-opt=-emulated-tls \
	--sort-common \
	--plugin-opt=-used-symbol-file=cpu/wl82/sdk_used_list.used \
	--plugin-opt=-enable-movable-region=true \
	--plugin-opt=-movable-region-section-prefix=.movable.slot. \
	--plugin-opt=-movable-region-stub-section-prefix=.movable.stub. \
	--plugin-opt=-movable-region-prefix=.movable.region. \
	--plugin-opt=-movable-region-stub-prefix=__movable_stub_ \
	--plugin-opt=-movable-region-stub-swi-number=-2 \
	--plugin-opt=-movable-region-map-file-list=apps/common/movable/funcname.txt \
	--plugin-opt=-movable-region-section-map-file-list=apps/common/movable/section.txt \
	--plugin-opt=-movable-region-exclude-func-file-list=apps/common/movable/exclude.txt \
	--plugin-opt=-pi32v2-large-program=true \
	--start-group \
	include_lib/newlib/pi32v2-lib/libm.a \
	include_lib/newlib/pi32v2-lib/libc.a \
	include_lib/newlib/pi32v2-lib/libcompiler_rt.a \
	--start-group \
	cpu/wl82/liba/cpu.a \
	cpu/wl82/liba/event.a \
	cpu/wl82/liba/system.a \
	cpu/wl82/liba/cfg_tool.a \
	cpu/wl82/liba/fs.a \
	cpu/wl82/liba/common_lib.a \
	cpu/wl82/liba/update.a \
	$(H2_JIELI_BOARD_LIBS) \
	--end-group \
	include_lib/c++/libstdc++/libemutls.a \
	include_lib/c++/libstdc++/libc++.a \
	include_lib/c++/libstdc++/libc++abi.a \
	-Tcpu/wl82/sdk.ld \
	-M=cpu/wl82/tools/sdk.map \
	--end-group \
	--plugin-opt=mcpu=r3 \
	--plugin-opt=-mattr=+fprev1

c_OBJS    := $(c_SRC_FILES:%.c=%.c.o)
S_OBJS    := $(S_SRC_FILES:%.S=%.S.o)
s_OBJS    := $(s_SRC_FILES:%.s=%.s.o)
cpp_OBJS  := $(cpp_SRC_FILES:%.cpp=%.cpp.o)
cxx_OBJS  := $(cxx_SRC_FILES:%.cxx=%.cxx.o)
cc_OBJS   := $(cc_SRC_FILES:%.cc=%.cc.o)

OBJS      := $(c_OBJS) $(S_OBJS) $(s_OBJS) $(cpp_OBJS) $(cxx_OBJS) $(cc_OBJS)
DEP_FILES := $(OBJS:%.o=%.d)

OBJS      := $(addprefix $(BUILD_DIR)/, $(OBJS))
DEP_FILES := $(addprefix $(BUILD_DIR)/, $(DEP_FILES))

VERBOSE ?= 0
ifeq ($(VERBOSE), 1)
QUITE :=
else
QUITE := @
endif

LINK_AT ?= 1

.PHONY: all clean pre_build
.SUFFIXES:

all: pre_build $(OUT_ELF)
	$(info +POST-BUILD)
	$(QUITE) $(RUN_POST_SCRIPT) sdk

pre_build:
	$(info +PRE-BUILD)
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P cpu/wl82/sdk_used_list.c -o cpu/wl82/sdk_used_list.used
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P apps/common/movable/section.c -o apps/common/movable/section.txt
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P cpu/wl82/sdk_ld.c -o cpu/wl82/sdk.ld
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P cpu/wl82/tools/download.c -o $(POST_SCRIPT)
	$(QUITE) $(FIXBAT) $(POST_SCRIPT)
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P cpu/wl82/tools/isd_config_rule.c -o cpu/wl82/tools/isd_config.ini
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -D__LD__ -E -P cpu/wl82/tools/isd_config_rule_loader.c -o cpu/wl82/tools/isd_config_loader.ini

clean:
	$(QUITE) $(RM) $(OUT_ELF)
	$(QUITE) $(RM) $(BUILD_DIR)

ifeq ($(LINK_AT), 1)
$(OUT_ELF): $(OBJS)
	$(info +LINK $@)
	$(shell $(MKDIR) $(@D))
	$(file >$(OBJ_FILE), $(OBJS))
	$(QUITE) $(LD) -o $(OUT_ELF) @$(OBJ_FILE) $(LFLAGS) $(LIBPATHS) $(LIBS)
else
$(OUT_ELF): $(OBJS)
	$(info +LINK $@)
	$(shell $(MKDIR) $(@D))
	$(QUITE) $(LD) -o $(OUT_ELF) $(OBJS) $(LFLAGS) $(LIBPATHS) $(LIBS)
endif

$(BUILD_DIR)/%.c.o : %.c
	$(info +CC $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(BUILD_DIR)/%.S.o : %.S
	$(info +AS $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(BUILD_DIR)/%.s.o : %.s
	$(info +AS $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(BUILD_DIR)/%.cpp.o : %.cpp
	$(info +CXX $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CXX) $(CXXFLAGS) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(BUILD_DIR)/%.cxx.o : %.cxx
	$(info +CXX $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CXX) $(CXXFLAGS) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

$(BUILD_DIR)/%.cc.o : %.cc
	$(info +CXX $<)
	$(QUITE) $(MKDIR) $(@D)
	$(QUITE) $(CXX) $(CXXFLAGS) $(CFLAGS) $(DEFINES) $(INCLUDES) -MMD -MF $(@:.o=.d) -c $< -o $@

-include $(DEP_FILES)

include $(H2_JIELI_PROJECT_RULES)

LFLAGS += -T $(H2_JIELI_LAYOUT_ROOT)/sdk_abi.ld

# The SDK pthread_once stub asserts; compiler-rt emutls needs a real once gate.
LFLAGS += --wrap=pthread_once

# Intercept Wi-Fi STA L2 RX frames ahead of lwIP so USB CDC-ECM owns IP/DHCP.
LFLAGS += --wrap=lwip_low_level_inputput_filter

# Extract the real supplicant so its strong definitions override wl_wifi weak stubs.
LFLAGS += --undefined=wpa_supplicant_get_state
