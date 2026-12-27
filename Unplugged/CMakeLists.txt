cmake_minimum_required(VERSION 3.20)
project(Unplugged VERSION 0.1.0 LANGUAGES CXX)

# Full inlining in the generated game code (MSVC /Ob2): about 17% less game
# time per frame than /Ob1 on the note highway, at the same compile time here.
set(PSPRECOMP_GENERATED_MSVC_INLINE "2" CACHE STRING "MSVC /Ob level for generated units")

# The name the Switch's Homebrew Menu shows for the .nro.
set(PORTABLEKIT_SWITCH_TITLE "Rock Band Replugged")
set(PORTABLEKIT_SWITCH_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/switch_icon.jpg")

# The framework lives next to this port, in ../PortableKit.
add_subdirectory(../PortableKit portablekit)

portablekit_add_game(UnpluggedNative
    PROFILE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    SOURCES host/unplugged_profile.cpp host/my_songs.cpp host/music_video.cpp host/menu_pointer.cpp host/hidden_marks.cpp host/touch_lanes.cpp host/tall_screen.cpp host/font_metrics.cpp)

# The program's icon on Windows.
if(WIN32)
    target_sources(UnpluggedNative PRIVATE assets/unplugged.rc)
endif()

# The menu's fonts, next to the program (GameProfile::ui_font, ui_title_font).
add_custom_command(TARGET UnpluggedNative POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:UnpluggedNative>/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Poppins-SemiBold.ttf
            ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/NewRocker-Regular.ttf
            $<TARGET_FILE_DIR:UnpluggedNative>/fonts)

# The program is named after the port, Rock Band Replugged.
# Android starts libmain.so.
if(NOT PORTABLEKIT_ANDROID_APP)
    set_target_properties(UnpluggedNative PROPERTIES OUTPUT_NAME Rockband_Replugged)
endif()
