CXX     := x86_64-w64-mingw32-g++
WINDRES := x86_64-w64-mingw32-windres

CXXFLAGS := -O2 -std=c++17 -Wall -Wextra -municode -mwindows -D_WIN32_WINNT=0x0A00
LDFLAGS  := -static -static-libgcc -static-libstdc++ -mwindows -municode
LIBS     := -luser32 -lgdi32 -lcomctl32 -lshell32 -ladvapi32

BUILD_DIR := build
DIST_DIR  := dist
TARGET    := $(DIST_DIR)/Key4Blocker.exe

.PHONY: all clean

all: $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(DIST_DIR):
	mkdir -p $(DIST_DIR)

$(BUILD_DIR)/resource.o: res/resource.rc res/app.manifest res/app_active.ico res/app_paused.ico src/resource.h | $(BUILD_DIR)
	$(WINDRES) -I src -I res res/resource.rc -O coff -o $@

$(TARGET): src/main.cpp src/resource.h $(BUILD_DIR)/resource.o | $(DIST_DIR)
	$(CXX) $(CXXFLAGS) src/main.cpp $(BUILD_DIR)/resource.o -o $@ $(LDFLAGS) $(LIBS)
	x86_64-w64-mingw32-strip $@

clean:
	rm -rf $(BUILD_DIR) $(DIST_DIR)
