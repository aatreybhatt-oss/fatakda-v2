CXX := clang++
CC := clang

BUILD_DIR := build
BIN_DIR := bin
TARGET := $(BIN_DIR)/fatakda
APP_BUNDLE := $(BIN_DIR)/Fatakda v2.app
GLFW_DYLIB := /opt/homebrew/opt/glfw/lib/libglfw.3.dylib
PORTAUDIO_DYLIB := /opt/homebrew/opt/portaudio/lib/libportaudio.2.dylib
SYPHON_INC_DIR := $(BUILD_DIR)/vendor/syphon-include
SYPHON_INC_LINK := $(SYPHON_INC_DIR)/Syphon

CXXFLAGS := -std=c++17 -O2 -Wall \
            -DPROJECTM_STATIC_DEFINE \
            -Isrc \
            -Ivendor/imgui \
            -Ivendor/imgui/backends \
            -Ivendor/btt \
            -Ivendor/projectm-install/include \
            -isystem vendor/link/include \
            -isystem vendor/link/modules/asio-standalone/include \
            -I$(SYPHON_INC_DIR) \
            -I/opt/homebrew/include

CFLAGS := -O2 -Wall \
          -Ivendor/btt

SYPHON_CFLAGS := -O2 -Wall \
                 -DGL_SILENCE_DEPRECATION \
                 -Wno-deprecated-declarations \
                 -DSYPHON_CORE_SHARE \
                 -Ivendor/syphon \
                 -I$(SYPHON_INC_DIR)

SYPHON_OBJCFLAGS := -O2 -Wall \
                    -DGL_SILENCE_DEPRECATION \
                    -Wno-deprecated-declarations \
                    -DSYPHON_CORE_SHARE \
                    -fobjc-arc \
                    -include vendor/syphon/Syphon_Prefix.pch \
                    -Ivendor/syphon \
                    -I$(SYPHON_INC_DIR)

LDFLAGS := -Wl,-headerpad_max_install_names \
           -L/opt/homebrew/lib \
           vendor/projectm-install/lib/libprojectM-4.a \
           -lglfw \
           -lportaudio \
           -framework OpenGL \
           -framework IOSurface \
           -framework Cocoa \
           -framework IOKit \
           -framework CoreAudio \
           -framework AudioToolbox \
           -framework CoreMIDI \
           -framework Foundation \
           -framework AVFoundation \
           -framework CoreMedia \
           -framework CoreVideo \
           -framework ImageIO \
           -framework CoreGraphics \
           -framework CoreText

CPP_SRCS := src/main.cpp \
            src/AudioEngine.cpp \
            src/LinkSync.cpp \
            src/TempoClock.cpp \
            src/ProjectMLayer.cpp \
            src/VisualRenderer.cpp \
            vendor/imgui/imgui.cpp \
            vendor/imgui/imgui_draw.cpp \
            vendor/imgui/imgui_tables.cpp \
            vendor/imgui/imgui_widgets.cpp \
            vendor/imgui/backends/imgui_impl_glfw.cpp \
            vendor/imgui/backends/imgui_impl_opengl3.cpp

MM_SRCS := src/MediaLayer.mm \
           src/MediaRecorder.mm \
           src/MidiClockInput.mm \
           src/SyphonOutput.mm \
           src/WindowUtils.mm

C_SRCS := vendor/btt/src/BTT.c \
          vendor/btt/src/DFT.c \
          vendor/btt/src/Filter.c \
          vendor/btt/src/STFT.c \
          vendor/btt/src/Statistics.c \
          vendor/btt/src/fastsin.c

SYPHON_C_SRCS := vendor/syphon/SyphonCGL.c \
                 vendor/syphon/SyphonDispatch.c \
                 vendor/syphon/SyphonOpenGLFunctions.c

SYPHON_M_SRCS := vendor/syphon/SyphonCFMessageReceiver.m \
                 vendor/syphon/SyphonCFMessageSender.m \
                 vendor/syphon/SyphonClient.m \
                 vendor/syphon/SyphonClientBase.m \
                 vendor/syphon/SyphonClientConnectionManager.m \
                 vendor/syphon/SyphonGLShader.m \
                 vendor/syphon/SyphonGLVertices.m \
                 vendor/syphon/SyphonIOSurfaceImageCore.m \
                 vendor/syphon/SyphonIOSurfaceImageLegacy.m \
                 vendor/syphon/SyphonImage.m \
                 vendor/syphon/SyphonImageBase.m \
                 vendor/syphon/SyphonMessageQueue.m \
                 vendor/syphon/SyphonMessageReceiver.m \
                 vendor/syphon/SyphonMessageSender.m \
                 vendor/syphon/SyphonMessaging.m \
                 vendor/syphon/SyphonOpenGLClient.m \
                 vendor/syphon/SyphonOpenGLImage.m \
                 vendor/syphon/SyphonOpenGLServer.m \
                 vendor/syphon/SyphonPrivate.m \
                 vendor/syphon/SyphonServer.m \
                 vendor/syphon/SyphonServerBase.m \
                 vendor/syphon/SyphonServerConnectionManager.m \
                 vendor/syphon/SyphonServerDirectory.m \
                 vendor/syphon/SyphonServerGLShader.m \
                 vendor/syphon/SyphonServerGLVertices.m \
                 vendor/syphon/SyphonServerRendererCoreGL.m \
                 vendor/syphon/SyphonServerRendererGL.m \
                 vendor/syphon/SyphonServerRendererLegacyGL.m

CPP_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(CPP_SRCS))
MM_OBJS := $(patsubst %.mm,$(BUILD_DIR)/%.o,$(MM_SRCS))
C_OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(C_SRCS))
SYPHON_C_OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SYPHON_C_SRCS))
SYPHON_M_OBJS := $(patsubst %.m,$(BUILD_DIR)/%.o,$(SYPHON_M_SRCS))
ALL_OBJS := $(CPP_OBJS) $(MM_OBJS) $(C_OBJS) $(SYPHON_C_OBJS) $(SYPHON_M_OBJS)
DEPS := $(patsubst %.o,%.d,$(ALL_OBJS))

.PHONY: all app clean run

all: $(TARGET)

app: $(TARGET)
	@echo "[BUNDLE] $(APP_BUNDLE)"
	@rm -rf "$(APP_BUNDLE)"
	@mkdir -p "$(APP_BUNDLE)/Contents/MacOS" \
	          "$(APP_BUNDLE)/Contents/Frameworks" \
	          "$(APP_BUNDLE)/Contents/Resources"
	@cp "$(TARGET)" "$(APP_BUNDLE)/Contents/MacOS/fatakda"
	@cp -L "$(GLFW_DYLIB)" "$(APP_BUNDLE)/Contents/Frameworks/libglfw.3.dylib"
	@cp -L "$(PORTAUDIO_DYLIB)" "$(APP_BUNDLE)/Contents/Frameworks/libportaudio.2.dylib"
	@chmod 755 "$(APP_BUNDLE)/Contents/MacOS/fatakda" \
	           "$(APP_BUNDLE)/Contents/Frameworks/libglfw.3.dylib" \
	           "$(APP_BUNDLE)/Contents/Frameworks/libportaudio.2.dylib"
	@install_name_tool -id "@executable_path/../Frameworks/libglfw.3.dylib" \
	                   "$(APP_BUNDLE)/Contents/Frameworks/libglfw.3.dylib"
	@install_name_tool -id "@executable_path/../Frameworks/libportaudio.2.dylib" \
	                   "$(APP_BUNDLE)/Contents/Frameworks/libportaudio.2.dylib"
	@install_name_tool \
	    -change "$(GLFW_DYLIB)" "@executable_path/../Frameworks/libglfw.3.dylib" \
	    -change "$(PORTAUDIO_DYLIB)" "@executable_path/../Frameworks/libportaudio.2.dylib" \
	    "$(APP_BUNDLE)/Contents/MacOS/fatakda"
	@cp packaging/Info.plist "$(APP_BUNDLE)/Contents/Info.plist"
	@cp packaging/AppIcon.icns "$(APP_BUNDLE)/Contents/Resources/AppIcon.icns"
	@mkdir -p "$(APP_BUNDLE)/Contents/Resources/fonts"
	@cp assets/fonts/*.ttf "$(APP_BUNDLE)/Contents/Resources/fonts/"
	@codesign --force --sign - "$(APP_BUNDLE)/Contents/Frameworks/libglfw.3.dylib"
	@codesign --force --sign - "$(APP_BUNDLE)/Contents/Frameworks/libportaudio.2.dylib"
	@codesign --force --sign - "$(APP_BUNDLE)/Contents/MacOS/fatakda"
	@codesign --force --deep --sign - "$(APP_BUNDLE)"
	@echo "App bundle complete: $(APP_BUNDLE)"

$(TARGET): $(ALL_OBJS) | $(BIN_DIR)
	@echo "[LINK] $@"
	@$(CXX) $(ALL_OBJS) $(LDFLAGS) -o $@
	@echo "Build complete: $@"

$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	@echo "[CXX] $<"
	@$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: %.mm | $(SYPHON_INC_LINK)
	@mkdir -p $(dir $@)
	@echo "[OBJCXX] $<"
	@$(CXX) $(CXXFLAGS) -fobjc-arc -MMD -MP -c $< -o $@

$(BUILD_DIR)/vendor/syphon/%.o: vendor/syphon/%.m | $(SYPHON_INC_LINK)
	@mkdir -p $(dir $@)
	@echo "[OBJC] $<"
	@$(CC) $(SYPHON_OBJCFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/vendor/syphon/%.o: vendor/syphon/%.c | $(SYPHON_INC_LINK)
	@mkdir -p $(dir $@)
	@echo "[CC]  $<"
	@$(CC) $(SYPHON_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "[CC]  $<"
	@$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(SYPHON_INC_LINK):
	@rm -rf $@
	@mkdir -p $@
	@cp -f vendor/syphon/*.h $@/
	@touch $@

-include $(DEPS)

$(BIN_DIR):
	@mkdir -p $(BIN_DIR)

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)

run: $(TARGET)
	./$(TARGET)
