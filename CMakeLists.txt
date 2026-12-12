cmake_minimum_required(VERSION 3.21)

project(PicViewer
    VERSION 1.0.1
    DESCRIPTION "A fast Windows Photos-like image and video viewer"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# On localized MSVC (e.g. Chinese) cl prints its /showIncludes prefix in UTF-8,
# but CMake's compiler detection may decode it with the ANSI code page. The
# mangled prefix makes Ninja drop all header dependencies, so header edits stop
# triggering rebuilds (stale objects, mismatched class layouts). Re-detect it.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    set(_pv_probe "${CMAKE_BINARY_DIR}/CMakeFiles/pv-showincludes")
    file(WRITE "${_pv_probe}/pv_probe.h" "")
    file(WRITE "${_pv_probe}/pv_probe.cpp" "#include \"pv_probe.h\"\n")
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /c pv_probe.cpp /Fopv_probe.obj
        WORKING_DIRECTORY "${_pv_probe}"
        OUTPUT_VARIABLE _pv_out
        ERROR_VARIABLE _pv_out
        ENCODING UTF8
    )
    if(_pv_out MATCHES "\n([^\n]*:)[ ]+[^\n]*pv_probe\\.h")
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_1}")
        set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_1}")
    endif()
endif()
find_package(Qt6 6.5 REQUIRED COMPONENTS
    Core
    Gui
    Quick
    QuickControls2
    Multimedia
    Svg
    Sql
    Test
    Widgets
    PrintSupport
)

qt_standard_project_setup()

set(PV_SOURCES
    src/main.cpp
    src/core/formatregistry.cpp
    src/core/mediascanner.cpp
    src/core/mediaindex.cpp
    src/core/mediamodel.cpp
    src/core/wicdecoder.cpp
    src/core/systemimageurl.cpp
    src/core/systemimageprovider.cpp
    src/core/mfthumbnail.cpp
    src/core/thumbnailprovider.cpp
    src/core/favoritesmanager.cpp
    src/core/appsettings.cpp
    src/core/fileassociation.cpp
    src/core/shellintegration.cpp
    src/core/exifreader.cpp
    src/core/browser.cpp
    src/core/platformutils.cpp
    src/core/dimensionstore.cpp
    src/core/justifiedlayout.cpp
    src/core/audioboost.cpp
)

set(PV_HEADERS
    src/core/formatregistry.h
    src/core/mediaitem.h
    src/core/mediascanner.h
    src/core/mediaindex.h
    src/core/mediamodel.h
    src/core/wicdecoder.h
    src/core/systemimageurl.h
    src/core/systemimageprovider.h
    src/core/mfthumbnail.h
    src/core/thumbnailprovider.h
    src/core/favoritesmanager.h
    src/core/appsettings.h
    src/core/fileassociation.h
    src/core/shellintegration.h
    src/core/exifreader.h
    src/core/browser.h
    src/core/platformutils.h
    src/core/dimensionstore.h
    src/core/justifiedlayout.h
    src/core/layoutsource.h
    src/core/audioboost.h
)

set(PV_QML_FILES
    qml/Theme.qml
    qml/Main.qml
    qml/components/IconButton.qml
    qml/components/MediaSlider.qml
    qml/components/ThumbCell.qml
    qml/components/Sidebar.qml
    qml/components/ThumbGrid.qml
    qml/components/ViewerPage.qml
    qml/components/Filmstrip.qml
    qml/components/FrostedPanel.qml
    qml/components/DetailPane.qml
    qml/components/SettingsDialog.qml
    qml/components/CollectionPicker.qml
    qml/components/CommandBar.qml
    qml/components/EmptyState.qml
    qml/components/Toast.qml
    qml/components/TitleBar.qml
    qml/components/TitleButton.qml
    qml/components/WindowResizer.qml
    qml/components/AppMenu.qml
    qml/components/AppMenuItem.qml
    qml/components/AppMenuSeparator.qml
qml/components/FolderPathTip.qml
qml/components/AppToolTip.qml
qml/components/AppSwitch.qml
qml/components/AppComboBox.qml
)

# Logo, in matching light and dark variants.
set(PV_ICON_RESOURCES
    resources/icons/glance-light.svg
    resources/icons/glance-dark.svg
)

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

# The CMake target and QML module keep the internal name "PicViewer"; the
# shipped executable is branded "Glance".
set(PV_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/glance.ico")
configure_file(resources/glance.rc.in "${CMAKE_CURRENT_BINARY_DIR}/glance.rc" @ONLY)
# The generated .rc text never changes, so declare the icon as a dependency or
# a redesigned logo would not reach the executable.
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/glance.rc"
    PROPERTIES OBJECT_DEPENDS "${PV_ICON_PATH}")

qt_add_executable(PicViewer WIN32 ${PV_SOURCES} ${PV_HEADERS}
    "${CMAKE_CURRENT_BINARY_DIR}/glance.rc")
set_target_properties(PicViewer PROPERTIES OUTPUT_NAME Glance)

qt_add_qml_module(PicViewer
    URI PicViewer
    VERSION 1.0
    RESOURCE_PREFIX "/qt/qml"
    QML_FILES ${PV_QML_FILES}
    RESOURCES ${PV_ICON_RESOURCES}
)

target_include_directories(PicViewer PRIVATE src src/core)

target_compile_definitions(PicViewer PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    PICVIEWER_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(PicViewer PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Multimedia
    Qt6::Svg
    Qt6::Sql
    Qt6::Widgets
    Qt6::PrintSupport
    shell32
    ole32
    oleaut32
    uuid
    windowscodecs
    shlwapi
    dwmapi
    mfplat
    mfreadwrite
    mfuuid
    propsys
)

install(TARGETS PicViewer
    BUNDLE DESTINATION .
    RUNTIME DESTINATION .
)

include(CTest)

if (BUILD_TESTING)
    qt_add_executable(favorites-tests
        tests/favorites_test.cpp
        src/core/favoritesmanager.h
        src/core/favoritesmanager.cpp
        src/core/formatregistry.h
        src/core/formatregistry.cpp
        src/core/mediaitem.h
        src/core/platformutils.h
        src/core/platformutils.cpp
        src/core/thumbnailprovider.h
        src/core/thumbnailprovider.cpp
        src/core/mfthumbnail.h
        src/core/mfthumbnail.cpp
        src/core/wicdecoder.h
        src/core/wicdecoder.cpp
        src/core/systemimageurl.h
        src/core/systemimageurl.cpp
        src/core/dimensionstore.h
        src/core/dimensionstore.cpp
        src/core/mediascanner.h
        src/core/mediascanner.cpp
        src/core/mediaindex.h
        src/core/mediaindex.cpp
        src/core/appsettings.h
        src/core/appsettings.cpp
    )

    target_include_directories(favorites-tests PRIVATE src src/core)
    target_compile_definitions(favorites-tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    target_link_libraries(favorites-tests PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Sql
        Qt6::Test
        ole32
        uuid
        windowscodecs
        mfplat
        mfreadwrite
        mfuuid
        propsys
    )
    add_test(NAME favorites COMMAND favorites-tests)

    set(PV_UI_TEST_SOURCES ${PV_SOURCES})
    list(REMOVE_ITEM PV_UI_TEST_SOURCES src/main.cpp)
    qt_add_executable(ui-tests tests/ui_test.cpp ${PV_UI_TEST_SOURCES} ${PV_HEADERS})
    set_target_properties(ui-tests PROPERTIES WIN32_EXECUTABLE FALSE)
    qt_add_qml_module(ui-tests
        URI PicViewer
        VERSION 1.0
        RESOURCE_PREFIX "/qt/qml"
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ui-test-qml"
        QML_FILES ${PV_QML_FILES}
        RESOURCES ${PV_ICON_RESOURCES}
    )
    target_include_directories(ui-tests PRIVATE src src/core)
    target_compile_definitions(ui-tests PRIVATE
        UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    )
    get_target_property(PV_LINK_LIBRARIES PicViewer LINK_LIBRARIES)
    target_link_libraries(ui-tests PRIVATE ${PV_LINK_LIBRARIES} Qt6::Test)
    add_test(NAME ui-interactions COMMAND ui-tests
        -o "${CMAKE_CURRENT_BINARY_DIR}/ui-test-results.txt,txt")
endif()

qt_generate_deploy_qml_app_script(
    TARGET PicViewer
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})
