# QmlIntegration provides the QML_ELEMENT macros the model headers use, without
# dragging in the QML engine — these stay headless model tests.
find_package(Qt6 6.5 REQUIRED COMPONENTS Test QmlIntegration Quick DBus)

# Each suite is its own executable so a crash in one cannot take the rest down,
# and so ctest reports them separately.
#
# The sources are compiled into the tests rather than linked from a library:
# the app target is a QML module, and pulling that in would drag the whole QML
# runtime into what are meant to be headless model tests.
function(omanta_test name)
    qt_add_executable(${name} ${name}.cpp ${ARGN})
    target_compile_definitions(${name} PRIVATE QT_NO_KEYWORDS)
    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Gui Qt6::Test Qt6::QmlIntegration Qt6::Quick PkgConfig::GIO PkgConfig::LIBARCHIVE PkgConfig::TINYSPARQL)
    add_test(NAME ${name} COMMAND ${name})

    # QTemporaryDir lands in /tmp, and the tests watch it with inotify.
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endfunction()

omanta_test(tst_directorymodel
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
)

omanta_test(tst_sortfilter
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/FileSortFilterModel.cpp
)

omanta_test(tst_navigation
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/NavigationHistory.cpp
    ${CMAKE_SOURCE_DIR}/src/Platform.cpp
    ${CMAKE_SOURCE_DIR}/src/Applications.cpp
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
)

omanta_test(tst_fileoperations
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperations.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
)

# Source-tree scan, not a running window: the rule it enforces is a property
# of the QML text, and a headless suite can check it in milliseconds.
omanta_test(tst_qmltext)
target_compile_definitions(tst_qmltext PRIVATE OMANTA_QML_DIR="${CMAKE_SOURCE_DIR}/qml")

omanta_test(tst_thumbnails
    ${CMAKE_SOURCE_DIR}/src/ThumbnailProvider.cpp
)

omanta_test(tst_properties
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/FileProperties.cpp
    ${CMAKE_SOURCE_DIR}/src/Applications.cpp
)

omanta_test(tst_openwith
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/Platform.cpp
    ${CMAKE_SOURCE_DIR}/src/Applications.cpp
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
)

omanta_test(tst_theme
    ${CMAKE_SOURCE_DIR}/src/SystemTheme.cpp
)
# The portal client is D-Bus; the test runs fine without a bus (calls just
# error out) but the symbols still have to link.
target_link_libraries(tst_theme PRIVATE Qt6::DBus)

omanta_test(tst_kinetic
    ${CMAKE_SOURCE_DIR}/src/KineticScroll.cpp
)
set_tests_properties(tst_kinetic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

omanta_test(tst_places
    ${CMAKE_SOURCE_DIR}/src/PlacesModel.cpp
    ${CMAKE_SOURCE_DIR}/src/ServerStore.cpp
    ${CMAKE_SOURCE_DIR}/src/Tailnet.cpp
    ${CMAKE_SOURCE_DIR}/src/Mounter.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_actions
    ${CMAKE_SOURCE_DIR}/src/UserActions.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_starred
    ${CMAKE_SOURCE_DIR}/src/StarredStore.cpp
    ${CMAKE_SOURCE_DIR}/src/StarredModel.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_servers
    ${CMAKE_SOURCE_DIR}/src/ServerStore.cpp
    ${CMAKE_SOURCE_DIR}/src/NetworkModel.cpp
    ${CMAKE_SOURCE_DIR}/src/Tailnet.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_batchrename
    ${CMAKE_SOURCE_DIR}/src/BatchRenamer.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperations.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_archives
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperations.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_settings
    ${CMAKE_SOURCE_DIR}/src/Settings.cpp
)

omanta_test(tst_tree
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryTreeModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/FileSortFilterModel.cpp
)

omanta_test(tst_search
    ${CMAKE_SOURCE_DIR}/src/SearchModel.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_fts
    ${CMAKE_SOURCE_DIR}/src/SearchModel.cpp
    ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
    ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

# Full application QML integration; never opens a window on the user's desktop.
target_link_libraries(tst_qmlviews PRIVATE Qt6::Test)
add_test(NAME tst_qmlviews COMMAND tst_qmlviews)
set_tests_properties(tst_qmlviews PROPERTIES TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
add_test(NAME tst_dropbox_helper COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tst_dropbox_helper.sh
    ${CMAKE_SOURCE_DIR}/packaging/bin/omanta-dropbox-link)
add_test(NAME tst_taildrop_helper COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tst_taildrop_helper.sh
    ${CMAKE_SOURCE_DIR}/packaging/bin/omanta-taildrop)
# The example action's script; skipped (77) where ffmpeg is not installed.
add_test(NAME example_resolve_audio COMMAND sh
    ${CMAKE_SOURCE_DIR}/examples/actions/resolve-audio/test.sh
    ${CMAKE_SOURCE_DIR}/examples/actions/resolve-audio/omanta-resolve-audio)
set_tests_properties(example_resolve_audio PROPERTIES SKIP_RETURN_CODE 77)

# Drives the real packaging/bin/omanta-switch inside a throwaway XDG home.
omanta_test(tst_switcher
    ${CMAKE_SOURCE_DIR}/src/DefaultFileManager.cpp
    ${CMAKE_SOURCE_DIR}/src/Settings.cpp
)
target_compile_definitions(tst_switcher PRIVATE
    OMANTA_SWITCH_SCRIPT="${CMAKE_SOURCE_DIR}/packaging/bin/omanta-switch"
    OMANTA_DESKTOP_FILE="${CMAKE_SOURCE_DIR}/packaging/omanta.desktop")

omanta_test(tst_faultrecovery
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperations.cpp
    ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp
    ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
)

omanta_test(tst_mounter
    ${CMAKE_SOURCE_DIR}/src/Mounter.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)

omanta_test(tst_picker
    ${CMAKE_SOURCE_DIR}/src/PickerFilter.cpp
)

omanta_test(tst_clipboardimage
    ${CMAKE_SOURCE_DIR}/src/Clipboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Location.cpp
)
set_tests_properties(tst_clipboardimage PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# No suite sees the machine's own tailnet: its machines would come and go in
# the sidebar and the Network view under test. tst_servers and tst_places
# point this at a stand-in themselves.
get_property(omanta_all_tests DIRECTORY PROPERTY TESTS)
set_property(TEST ${omanta_all_tests} APPEND PROPERTY
    ENVIRONMENT "OMANTA_TAILSCALE=/nonexistent/tailscale")
