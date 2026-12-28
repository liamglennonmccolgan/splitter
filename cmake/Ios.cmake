# Settings for iOS builds (`cmake --preset ios`, on a Mac with Xcode). See "iOS" in
# docs/ARCHITECTURE.md. Included before the dependencies, so that they follow them too.
#
#   -DSPLITTER_IOS_TEAM=ABCDE12345     sign for real devices with this Apple developer team
#   -DSPLITTER_IOS_BUNDLE_PREFIX=...   app ids are <prefix>.<game>. Apple gives each id to one
#                                      team only, so set your own ("com.example") for devices.
#   -DSPLITTER_COOKED=DIR              take assets from DIR/<game>, made by splitter_cook,
#                                      where that folder exists
if(NOT IOS)
    return()
endif()

set(SPLITTER_IOS_TEAM "" CACHE STRING "Apple developer team that signs the apps")
set(SPLITTER_IOS_BUNDLE_PREFIX "org.splitter" CACHE STRING "Start of every app's id")
set(SPLITTER_COOKED "" CACHE PATH "Folder with cooked assets, one folder for each game")

# splitter_ios_app(<target> TITLE <name> [ASSETS <dir>])
# Makes a game's bundle an app that can be installed: its name, icon, orientation, and assets.
function(splitter_ios_app target)
    cmake_parse_arguments(ARG "" "TITLE;ASSETS" "" ${ARGN})
    string(REGEX REPLACE "^splitter_" "" name ${target})
    set(shared "${PROJECT_SOURCE_DIR}/ios")

    # Copied into the bundle as they are, folders whole.
    set(resources "${shared}/Assets.xcassets" "${shared}/PrivacyInfo.xcprivacy")
    if(ARG_ASSETS)
        list(APPEND resources "${ARG_ASSETS}")
    endif()
    target_sources(${target} PRIVATE ${resources})
    set_source_files_properties(${resources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

    set(SPLITTER_IOS_TITLE "${ARG_TITLE}") # used in Info.plist.in
    configure_file("${shared}/Info.plist.in" "${CMAKE_CURRENT_BINARY_DIR}/${target}.plist" @ONLY)
    set_target_properties(${target} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${target}.plist"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${SPLITTER_IOS_BUNDLE_PREFIX}.${name}"
        XCODE_ATTRIBUTE_MARKETING_VERSION "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "1"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2" # iPhone and iPad
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${SPLITTER_IOS_TEAM}"
        # For Product > Archive.
        XCODE_ATTRIBUTE_SKIP_INSTALL "NO"
        XCODE_ATTRIBUTE_INSTALL_PATH "$(LOCAL_APPS_DIR)"
        # A scheme for each game, which runs it optimized but with debug information.
        XCODE_GENERATE_SCHEME TRUE
        XCODE_SCHEME_LAUNCH_CONFIGURATION "RelWithDebInfo")
endfunction()
