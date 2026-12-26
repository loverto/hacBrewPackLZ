# Called from build.sh, in the freshly staged switch/ directory.
CXX := aarch64-none-elf-g++
CC := aarch64-none-elf-gcc
SERVICE := ../store-service
NX := $(DEVKITPRO)/libnx
PORTLIBS := $(DEVKITPRO)/portlibs/switch
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
SDK := -I$(NX)/include -I$(PORTLIBS)/include
USB := third_party/libusbhsfs
INC := $(USB)/include third_party/qrcodegen build
FLAGS := -g -Wall -O2 -ffunction-sections $(ARCH) -D__SWITCH__
CXXFLAGS := $(FLAGS) -std=gnu++17 $(SDK)

# Supply the service entry point, offline platform and allocator instead of
# nx_main, nx_remote and the standalone application's global new/delete.
VPATH := core app nx third_party/qrcodegen
# Freeze the original link order independently of the user's locale. Both
# app_inside.o and app.o define a weak App::Inside destructor; order matters.
ENGINE := app_actions app_built app_draw app_help app_input app_inside app_lists \
          app_mono_font app app_picture app_problems app_saved app_work build \
          canvas cardcheck common console crypto lz4 nacp nca ncaout ncz \
          nx_console nx_ipc qrcodegen remote source title ui_i18n zstd
OBJECTS := $(addprefix build/,$(addsuffix .o,$(ENGINE)))
ADAPTER := $(addprefix $(SERVICE)/obj/,arena.o engine.o server.o stacks.o startup.o sys.o)

$(SERVICE)/service.elf: $(ADAPTER) $(OBJECTS)
	$(CXX) -specs=$(NX)/switch.specs $(ARCH) -Wl,--gc-sections \
		-L$(PORTLIBS)/lib -L$(NX)/lib $^ $(USB)/lib/libusbhsfs.a \
		-lntfs-3g -llwext4 -lz -lnx -lm -o $@

$(SERVICE)/obj/sys.o: nx/nx_sys.cpp
$(filter-out $(SERVICE)/obj/sys.o,$(ADAPTER)): $(SERVICE)/obj/%.o: $(SERVICE)/%.cpp
$(ADAPTER):
	$(CXX) $(ARCH) -O2 -ffunction-sections -fdata-sections -Wall -D__SWITCH__ \
		-std=gnu++17 $(SDK) -I$(USB)/include -Ithird_party/qrcodegen \
		-I. -Inx -I$(SERVICE) -c $< -o $@

build/nx_console.o: EXTRA := -I$(SERVICE) -DHBP_COMPARE_PROBE
build/console.o build/nx_console.o: build/%.o: %.cpp
	$(CXX) $(CXXFLAGS) $(addprefix -I,$(INC)) $(EXTRA) -c $< -o $@

build/%.o: %.cpp
	cd build && $(CXX) $(CXXFLAGS) $(addprefix -I,$(abspath $(INC))) \
		-I$(abspath $(SERVICE)) -c $(abspath $<) -o $(@F)
build/%.o: %.c
	cd build && $(CC) $(FLAGS) $(SDK) $(addprefix -I,$(abspath $(INC))) -c $(abspath $<) -o $(@F)
