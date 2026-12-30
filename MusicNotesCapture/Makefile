export THEOS ?= $(HOME)/theos
export TARGET = iphone:clang:16.5:15.0
export ARCHS = arm64 arm64e
export DEBUG = 0
export FINALPACKAGE = 1
include $(THEOS)/makefiles/common.mk
TWEAK_NAME = MusicNotesCapture
MusicNotesCapture_FILES = Capture.cpp
MusicNotesCapture_FRAMEWORKS = AudioToolbox Accelerate CoreFoundation
MusicNotesCapture_LIBRARIES =
MusicNotesCapture_CCFLAGS = -std=c++17 -fblocks -O2 -Wall -Wextra -Werror=return-type
include $(THEOS_MAKE_PATH)/tweak.mk
