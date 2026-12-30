export THEOS ?= $(HOME)/theos
export TARGET ?= iphone:clang:16.5:15.0
export ARCHS ?= arm64 arm64e
export THEOS_PACKAGE_SCHEME ?= roothide
export DEBUG = 0
export FINALPACKAGE = 1

INSTALL_TARGET_PROCESSES = SpringBoard

TWEAK_NAME = MusicNotes
MusicNotes_FILES = Tweak.x
MusicNotes_CFLAGS = -fobjc-arc
MusicNotes_FRAMEWORKS = UIKit Foundation CoreGraphics MediaPlayer
# v1.0.0: link NO substrate/roothide libraries. The dylib uses no
# substrate symbols, and linking libroothide forced dyld to resolve
# @loader_path/.jbroot/usr/lib/libroothide.dylib before loading the
# dylib at all — a silent load failure if that .jbroot symlink is
# missing in DynamicLibraries. jbroot is computed via dladdr now.
# MediaPlayer is a system framework only (play-state detection).
MusicNotes_LIBRARIES =

include $(THEOS)/makefiles/common.mk
include $(THEOS_MAKE_PATH)/tweak.mk
SUBPROJECTS += MusicNotesPrefs
include $(THEOS_MAKE_PATH)/aggregate.mk
