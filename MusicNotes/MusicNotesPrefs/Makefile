BUNDLE_NAME = MusicNotesPrefs
MusicNotesPrefs_FILES = MusicNotesRootListController.m
MusicNotesPrefs_FRAMEWORKS = UIKit Foundation CoreGraphics
MusicNotesPrefs_PRIVATE_FRAMEWORKS = Preferences
MusicNotesPrefs_CFLAGS = -fobjc-arc
# v1.0.3: no substrate/roothide library links (see root Makefile).
# The prefs controller resolves jbroot via dladdr, like the dylib.
MusicNotesPrefs_LIBRARIES =
MusicNotesPrefs_INSTALL_PATH = /Library/PreferenceBundles
include $(THEOS)/makefiles/common.mk
include $(THEOS_MAKE_PATH)/bundle.mk
