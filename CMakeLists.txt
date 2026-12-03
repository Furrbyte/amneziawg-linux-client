cmake_minimum_required(VERSION 3.24)
project(furrbyte-amneziawg VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

option(BUILD_GUI "Build the Qt/QML desktop client" ON)
option(BUILD_DAEMON "Build furrbyte-awgd (Rust) with cargo" ON)
set(CARGO "cargo" CACHE STRING "cargo executable")
set(CARGO_FLAGS "--locked" CACHE STRING "Extra cargo flags, e.g. '--frozen --offline' for vendored builds")
set(AWG_SOCKET "/run/furrbyte-amneziawg.sock" CACHE STRING "furrbyte-awgd socket path")
set(SYSTEMD_UNIT_DIR "${CMAKE_INSTALL_PREFIX}/lib/systemd/system" CACHE PATH "systemd system unit directory")

set(AWG_LIBEXEC_DIR "${CMAKE_INSTALL_FULL_LIBEXECDIR}/furrbyte-amneziawg")
set(AWGD_PATH "${AWG_LIBEXEC_DIR}/furrbyte-awgd")

# ---------------------------------------------------------------- daemon (Rust)
if(BUILD_DAEMON)
    separate_arguments(_cargo_flags UNIX_COMMAND "${CARGO_FLAGS}")
    set(_awgd_bin "${CMAKE_CURRENT_BINARY_DIR}/cargo/release/furrbyte-awgd")
    add_custom_command(
        OUTPUT "${_awgd_bin}"
        COMMAND ${CMAKE_COMMAND} -E env
                "FURRBYTE_AWG_LIBEXECDIR=${AWG_LIBEXEC_DIR}"
                "CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/cargo"
                ${CARGO} build --release ${_cargo_flags}
                --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/daemon/Cargo.toml"
        DEPENDS daemon/Cargo.toml daemon/Cargo.lock
                daemon/src/main.rs daemon/src/config.rs daemon/src/polkit.rs
                daemon/src/process.rs daemon/src/server.rs daemon/src/service.rs
        COMMENT "Building furrbyte-awgd with cargo"
        VERBATIM)
    add_custom_target(furrbyte-awgd ALL DEPENDS "${_awgd_bin}")
    install(PROGRAMS "${_awgd_bin}" DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/furrbyte-amneziawg")
endif()

install(PROGRAMS data/libexec/resolvconf DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/furrbyte-amneziawg")
configure_file(data/systemd/furrbyte-awgd.service.in furrbyte-awgd.service @ONLY)
set(LIBEXEC_DIR "${AWG_LIBEXEC_DIR}")
configure_file(data/systemd/awg-quick@.service.d/10-furrbyte.conf.in 10-furrbyte.conf @ONLY)
install(FILES data/systemd/furrbyte-awgd.socket "${CMAKE_CURRENT_BINARY_DIR}/furrbyte-awgd.service"
        DESTINATION "${SYSTEMD_UNIT_DIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/10-furrbyte.conf" DESTINATION "${SYSTEMD_UNIT_DIR}/awg-quick@.service.d")
install(FILES data/polkit/org.furrbyte.amneziawg.policy DESTINATION "${CMAKE_INSTALL_DATADIR}/polkit-1/actions")
install(FILES data/amneziawg.conf.example DESTINATION "${CMAKE_INSTALL_DATADIR}/furrbyte-amneziawg")

# ---------------------------------------------------------------- GUI (Qt/QML)
if(BUILD_GUI)
    add_subdirectory(gui)
    install(FILES data/org.furrbyte.amneziawg.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES data/icons/org.furrbyte.amneziawg.svg
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
endif()
