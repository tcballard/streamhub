D := build/arm
CXX := $(shell command -v ccache) aarch64-linux-gnu-g++
QT := wayland-client Qt6QuickControls2 Qt6Quick Qt6OpenGL Qt6DBus Qt6Svg Qt6Network Qt6Qml mpv sqlite3 openssl libsecret-1 glib-2.0
WPE := wpe-webkit-2.0 wpe-platform-2.0 wpe-platform-wayland-2.0 wayland-client json-c
FLAGS := -std=c++17 -O2 -MMD -MP -fPIC -Isrc -DOMARCHY_HAS_LIBSECRET=1 -DQT_NO_DEBUG
LINK := -Wl,--allow-shlib-undefined -L$(PKG_CONFIG_SYSROOT_DIR)/usr/lib -Wl,-rpath-link,$(PKG_CONFIG_SYSROOT_DIR)/usr/lib
OBJ := $(patsubst src/%.cpp,$(D)/%.o,$(wildcard src/*.cpp)) $(patsubst src/%.h,$(D)/moc_%.o,$(shell grep -l Q_OBJECT src/*.h)) $(D)/resources.o
OBJ += $(D)/streamhub-idle.o
all: $(D)/streamhub $(D)/streamhub-youtube $(D)/streamhub-siri-remote $(D)/streamhub-wpe $(D)/streamhub-open
$(D)/streamhub-open: bin/streamhub-open.cpp wpe/profile_owner.h wpe/providers.h
	$(CXX) $(FLAGS) $(shell pkg-config --cflags gio-2.0) $< $(LINK) $(shell pkg-config --libs gio-2.0) -o $@
IDLE_XML := /usr/share/wayland-protocols/unstable/idle-inhibit/idle-inhibit-unstable-v1.xml
QTINC := $(PKG_CONFIG_SYSROOT_DIR)/usr/include/qt6
QTV := $(shell pkg-config --modversion Qt6Gui)
$(D)/streamhub-idle.h: $(IDLE_XML)
	wayland-scanner client-header $< $@
$(D)/streamhub-idle.c: $(IDLE_XML)
	wayland-scanner private-code $< $@
$(D)/streamhub-idle.o: $(D)/streamhub-idle.c
	aarch64-linux-gnu-gcc -fPIC -O2 -I$(PKG_CONFIG_SYSROOT_DIR)/usr/include -c $< -o $@
$(D)/streamhub-xdg.h: /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
	wayland-scanner client-header $< $@
$(D)/waylandidle.o: $(D)/streamhub-idle.h $(D)/streamhub-xdg.h
$(D)/waylandidle.o: FLAGS += -DSTREAMHUB_WAYLAND_IDLE=1 -DSTREAMHUB_WAYLAND_IDENTITY=1 -I$(D) -I$(QTINC)/QtGui/$(QTV) -I$(QTINC)/QtGui/$(QTV)/QtGui -I$(QTINC)/QtCore/$(QTV)
# The ARM build already omits WebEngine, so both entries can share one ELF.
$(D)/streamhub-youtube: $(D)/streamhub
	ln -sfn streamhub $@
$(D)/streamhub: $(OBJ)
	$(CXX) $^ $(LINK) $(shell pkg-config --libs $(QT)) -o $@
$(D)/streamhub-siri-remote: remote/siri_remote_daemon.cpp $(wildcard remote/*.h)
	$(CXX) $(FLAGS) -I$(PKG_CONFIG_SYSROOT_DIR)/usr/include $< $(LINK) -lopus -o $@
ACTIVATION_XML := /usr/share/wayland-protocols/staging/xdg-activation/xdg-activation-v1.xml
$(D)/streamhub-activation.h: $(ACTIVATION_XML)
	wayland-scanner client-header $< $@
$(D)/streamhub-activation.c: $(ACTIVATION_XML)
	wayland-scanner private-code $< $@
$(D)/streamhub-activation.o: $(D)/streamhub-activation.c
	aarch64-linux-gnu-gcc -fPIC -O2 -I$(PKG_CONFIG_SYSROOT_DIR)/usr/include -c $< -o $@
$(D)/streamhub-wpe: wpe/streamhub_wpe.cpp $(wildcard wpe/*.h) $(D)/streamhub-idle.h $(D)/streamhub-idle.o $(D)/streamhub-activation.h $(D)/streamhub-activation.o
	$(CXX) $(FLAGS) -DSTREAMHUB_WPE_IDLE=1 -DSTREAMHUB_WPE_ACTIVATION=1 -I$(D) $(shell pkg-config --cflags $(WPE)) $< $(D)/streamhub-idle.o $(D)/streamhub-activation.o $(LINK) $(shell pkg-config --libs $(WPE)) -o $@
$(D)/moc_%.cpp: src/%.h
	/usr/lib/qt6/moc $(shell pkg-config --cflags-only-I $(QT)) $< -o $@
.PHONY: check-rcc-clock
$(D)/rcc-clock: check-rcc-clock
	@printf '%s\n' "$${SOURCE_DATE_EPOCH:-local}" | cmp -s - "$@" || printf '%s\n' "$${SOURCE_DATE_EPOCH:-local}" > "$@"
$(D)/resources.cpp: src/resources.qrc $(shell /usr/lib/qt6/rcc --list src/resources.qrc) $(D)/rcc-clock
	/usr/lib/qt6/rcc $< -o $@
$(D)/%.o: src/%.cpp
	$(CXX) $(FLAGS) $(shell pkg-config --cflags $(QT)) -c $< -o $@
$(D)/%.o: $(D)/%.cpp
	$(CXX) $(FLAGS) $(shell pkg-config --cflags $(QT)) -c $< -o $@
.SECONDARY:
-include $(wildcard $(D)/*.d)

# Target-only smoke checks. Never ship these as part of the application.
smoke: $(D)/arm_decode $(D)/dictation_tests
$(D)/arm_decode: tests/arm_decode.cpp src/mpvprofile.h
	$(CXX) $(FLAGS) -I$(PKG_CONFIG_SYSROOT_DIR)/usr/include $< $(LINK) -lmpv -o $@
$(D)/dictation_tests: tests/dictation.cpp $(wildcard remote/*.h)
	$(CXX) $(FLAGS) -I$(PKG_CONFIG_SYSROOT_DIR)/usr/include $< $(LINK) -lopus -o $@
