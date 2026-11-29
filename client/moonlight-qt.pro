TEMPLATE = subdirs
SUBDIRS = \
    moonlight-common-c \
    qmdnsengine \
    app \
    h264bitstream

# Build the dependencies in parallel before the final app
app.depends = qmdnsengine moonlight-common-c h264bitstream
win32:!winrt {
    SUBDIRS += AntiHooking
    app.depends += AntiHooking

    # StreamLight's LG TV service (StreamLightService.exe) and self-updater
    # (StreamLightUpdater.exe) were never built here and are no longer in the tree.
}

# PyroWave codec library (6.4.0, from Nonary's vrr18; see pyrowave/VENDOR.txt). Must match
# the condition in app/app.pro. Windows only here: the Linux branch of Nonary's .pro is not taken.
win32:!winrt:contains(QT_ARCH, x86_64):!disable-pyrowave {
    SUBDIRS += pyrowave
    app.depends += pyrowave
}
# Phase Desk: Linux too, with feature parity with the Windows build. The codec decodes in Vulkan
# and hands frames to the libplacebo Vulkan renderer.
linux:!android:contains(QT_ARCH, x86_64):!disable-pyrowave {
    SUBDIRS += pyrowave
    app.depends += pyrowave
}

# Support debug and release builds from command line for CI
CONFIG += debug_and_release

# Run our compile tests
load(configure)
qtCompileTest(SL)
qtCompileTest(EGL)
