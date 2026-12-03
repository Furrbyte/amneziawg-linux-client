set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Qml Quick QuickControls2)
find_package(ZLIB REQUIRED)
qt_policy(SET QTP0001 NEW)
if(QT_KNOWN_POLICY_QTP0004)
    qt_policy(SET QTP0004 NEW)
endif()

qt_add_executable(furrbyte-amneziawg
    src/main.cpp
    src/appcontroller.h src/appcontroller.cpp
    src/tunnelmanager.h src/tunnelmanager.cpp
    src/daemonclient.h src/daemonclient.cpp
    src/amneziakey.h src/amneziakey.cpp
    src/awgkeys.h src/awgkeys.cpp
    src/ziparchive.h src/ziparchive.cpp
)

# Make the icon resolvable as qml/icons/... relative to Main.qml.
set_source_files_properties(../data/icons/org.furrbyte.amneziawg.svg
    PROPERTIES QT_RESOURCE_ALIAS qml/icons/org.furrbyte.amneziawg.svg)

qt_add_qml_module(furrbyte-amneziawg
    URI org.furrbyte.amneziawg
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/TunnelDetails.qml
        qml/EditDialog.qml
        qml/ImportKeyDialog.qml
    SOURCES
        src/confighighlighter.h src/confighighlighter.cpp
    RESOURCES
        ../data/icons/org.furrbyte.amneziawg.svg
)

target_compile_definitions(furrbyte-amneziawg PRIVATE
    FURRBYTE_AWG_VERSION="${PROJECT_VERSION}"
    FURRBYTE_AWG_SOCKET="${AWG_SOCKET}")

target_include_directories(furrbyte-amneziawg PRIVATE src)
target_link_libraries(furrbyte-amneziawg PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2
    ZLIB::ZLIB)

install(TARGETS furrbyte-amneziawg RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(tst_import tests/tst_import.cpp
        src/amneziakey.cpp src/awgkeys.cpp src/ziparchive.cpp)
    target_include_directories(tst_import PRIVATE src)
    target_link_libraries(tst_import PRIVATE Qt6::Core Qt6::Test ZLIB::ZLIB)
    add_test(NAME tst_import COMMAND tst_import)
endif()
