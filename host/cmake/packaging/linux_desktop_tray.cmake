# The machine host has no desktop bus. Start its optional companion only from
# the user's XDG autostart session, never from a privileged service or hook.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR SUNSHINE_BUILD_APPIMAGE OR
        SUNSHINE_BUILD_FLATPAK OR SUNSHINE_BUILD_STEAMOS OR NOT SUNSHINE_TRAY STREQUAL "1")
    return()
endif()

get_filename_component(_tray_source_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
configure_file("${_tray_source_root}/packaging/linux/vibepollo-tray.desktop.in"
        "${CMAKE_CURRENT_BINARY_DIR}/vibepollo-tray.desktop" @ONLY)
install(PROGRAMS "${_tray_source_root}/packaging/linux/vibepollo-tray.py"
        DESTINATION "${CMAKE_INSTALL_BINDIR}" RENAME "vibepollo-tray")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/vibepollo-tray.desktop"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/vibepollo-tray.desktop"
        DESTINATION "${CMAKE_INSTALL_FULL_SYSCONFDIR}/xdg/autostart")
# Phase Desk Host: black-and-white tray icons (symbolic, recoloured by the panel).
file(GLOB _tray_symbolic_icons "${_tray_source_root}/packaging/linux/icons/*-symbolic.svg")
install(FILES ${_tray_symbolic_icons}
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/status")
set(VIBEPOLLO_DESKTOP_TRAY_PACKAGED TRUE)
