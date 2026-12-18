cmake_minimum_required(VERSION 3.21)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)  # timestamps of downloaded archives
endif()

project(NotePass LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC OBJCXX)
endif()

# Release builds pass these from the Build/Release workflow. A build without a
# version (0.0.0) is a development build and never updates itself.
set(NOTEPASS_VERSION "0.0.0" CACHE STRING "Version embedded in the program")
set(NOTEPASS_REPOSITORY "" CACHE STRING "GitHub repository (owner/name) that updates come from")
option(NOTEPASS_BUILD_TESTS "Build the unit tests" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# A small program: optimise for size and let the linker drop unused code.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no DLLs to install
    add_compile_options(/utf-8 $<$<CONFIG:Release>:/O1> $<$<CONFIG:Release>:/Gw>)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    # No run-time type information: neither the app nor FLTK asks for a type at
    # run time (typeid, dynamic_cast). Saves about 3 %; exceptions still work.
    string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/GR->)
    add_compile_definitions(_HAS_STATIC_RTTI=0)
else()
    add_compile_options($<$<CONFIG:Release>:-Os> -ffunction-sections -fdata-sections)
    # No run-time type information, as for MSVC above. The macOS .mm files are
    # Objective-C++ and must match, or their classes ask for missing type data.
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fno-rtti>)
    if(APPLE)
        add_link_options(-Wl,-dead_strip $<$<CONFIG:Release>:-Wl,-x>)
    else()
        add_link_options(-Wl,--gc-sections $<$<CONFIG:Release>:-s>)
    endif()
endif()

# Optimise the program as a whole, FLTK included. (MinGW, used only for testing,
# cannot do this for a static program.)
if(NOT MINGW)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

# ── Monocypher (vendored) ──────────────────────────────────────────────────
add_library(monocypher STATIC assets/third_party/monocypher/monocypher.c)
target_include_directories(monocypher PUBLIC assets/third_party/monocypher)

# ── Core (no windows): encryption, storage, updates ────────────────────────
add_library(notepass_core STATIC
    src/crypto.cpp
    src/image.cpp
    src/platform.cpp
    src/program_size.cpp
    src/sha256.cpp
    src/updater.cpp
    src/vault.cpp)
target_include_directories(notepass_core PUBLIC src)
target_link_libraries(notepass_core PUBLIC monocypher)
target_compile_definitions(notepass_core PRIVATE
    NOTEPASS_VERSION="${NOTEPASS_VERSION}"
    NOTEPASS_REPOSITORY="${NOTEPASS_REPOSITORY}")
if(WIN32)
    target_compile_definitions(notepass_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(notepass_core PUBLIC advapi32 bcrypt)
endif()
target_compile_options(notepass_core PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/W4,-Wall;-Wextra>)

# ── FLTK, built from source as a static library ────────────────────────────
foreach(part FORMS FLUID FLTK_OPTIONS TEST GL HTML_DOCS PDF_DOCS)
    set(FLTK_BUILD_${part} OFF CACHE BOOL "" FORCE)
endforeach()
set(FLTK_MSVC_RUNTIME_DLL OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_PRINT_SUPPORT OFF CACHE BOOL "" FORCE)
set(FLTK_OPTION_SVG OFF CACHE BOOL "" FORCE)
foreach(library LIBJPEG LIBPNG ZLIB)
    set(FLTK_USE_SYSTEM_${library} OFF CACHE BOOL "" FORCE)
endforeach()
# Linux: X11 windows (also used on Wayland desktops), drawn with Cairo and
# Pango for smooth shapes and text in all languages.
set(FLTK_BACKEND_WAYLAND OFF CACHE BOOL "" FORCE)
if(UNIX AND NOT APPLE)
    set(FLTK_USE_PANGO ON CACHE BOOL "" FORCE)
    set(FLTK_GRAPHICS_CAIRO ON CACHE BOOL "" FORCE)
endif()

include(FetchContent)
FetchContent_Declare(fltk
    URL https://github.com/fltk/fltk/releases/download/release-1.4.5/fltk-1.4.5-source.tar.gz
    URL_HASH SHA256=eede1fb2b8e9c2e581e77082e15252145855c79aad30070ee3b24aabe2f926f1)
FetchContent_MakeAvailable(fltk)
# The app shows no image files; build these only if something needs them.
foreach(unused fltk_images fltk_jpeg fltk_png fltk_z)
    if(TARGET ${unused})
        set_target_properties(${unused} PROPERTIES EXCLUDE_FROM_ALL TRUE EXCLUDE_FROM_DEFAULT_BUILD TRUE)
    endif()
endforeach()

# Small corrections to the FLTK source. Stops if the text to replace is not
# there any more, for example after an FLTK update.
function(patch_fltk file old new)
    file(READ "${fltk_SOURCE_DIR}/${file}" code)
    string(FIND "${code}" "${new}" patched)
    if(patched EQUAL -1)
        string(FIND "${code}" "${old}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "The correction for FLTK's ${file} does not fit this version.")
        endif()
        string(REPLACE "${old}" "${new}" code "${code}")
        file(WRITE "${fltk_SOURCE_DIR}/${file}" "${code}")
    endif()
endfunction()

# Up and Down put the cursor in the wrong place in lines with a tab.
patch_fltk(src/Fl_Text_Display.cxx
    "double xAbs = (mode==GET_WIDTH) ? startX : startX+mHorizOffset-text_area.x;"
    "double xAbs = startX - X;")
# A tab that ends right behind a word looks like no tab: go to the next stop.
patch_fltk(src/Fl_Text_Display.cxx
    "w = ((int(xAbs/tab)+1)*tab) - xAbs;"
    "w = ((int(xAbs/tab + 0.15)+1)*tab) - xAbs;")
patch_fltk(src/Fl_Text_Display.cxx
    "return (((xPix/tab)+1)*tab) - xPix;"
    "return ((int(double(xPix)/tab + 0.15)+1)*tab) - xPix;")
# The cursor is drawn as two lines, with a gap between them at 150 % scaling.
patch_fltk(src/Fl_Text_Display.cxx
    "    nSegs = 2;\n  }\n  fl_color( mCursor_color );\n"
    "  }\n  fl_color( mCursor_color );\n  if (mCursorStyle == SIMPLE_CURSOR) fl_rectf(X, Y, 2, fontHeight);\n")
# Leave out the drawings for "@" symbols in labels; the app has none.
patch_fltk(src/fl_symbols.cxx "  if (beenhere) return;\n  beenhere = 1;\n" "  return;\n")
# FLTK reads its options from preference files (fltk.org/fltk.prefs) and may
# write them. Use the built-in defaults instead: no file access, smaller program.
set(defaults "struct { void get(const char *, int &value, int fallback) { value = fallback; } } opt_prefs;")
patch_fltk(src/Fl.cxx
    "Fl_Preferences prefs(Fl_Preferences::CORE_SYSTEM, \"fltk.org\", \"fltk\");\n      Fl_Preferences opt_prefs(prefs, \"options\");"
    "${defaults}")
patch_fltk(src/Fl.cxx
    "Fl_Preferences prefs(Fl_Preferences::CORE_USER, \"fltk.org\", \"fltk\");\n      Fl_Preferences opt_prefs(prefs, \"options\");"
    "${defaults} // user")
# FLTK's own message box is needed only for a warning about loading text files,
# which the app never does.
patch_fltk(src/Fl_Text_Buffer.cxx
    "  fl_alert(\"%s\", text->file_encoding_warning_message);"
    "  (void)text;")
# The background tile of the "plastic" look: made only if that look is used.
patch_fltk(src/Fl_get_system_colors.cxx
    "static Fl_Pixmap        tile(tile_xpm);"
    "static Fl_Pixmap &tile_image() { static Fl_Pixmap image(tile_xpm); return image; }\n#define tile tile_image()")
if(WIN32)
    # FLTK brings its own rint() and copysign() for old compilers. The C runtime
    # has both, and on ARM64 the linker refuses the second rint().
    patch_fltk(FL/math.h
        "#  if (defined(_WIN32) || defined(CRAY)) && !defined(__MINGW32__)"
        "#  if defined(CRAY) && !defined(__MINGW32__)")
elseif(NOT APPLE)
    # The app pastes only text. Pasting an image would go through a file in /tmp.
    patch_fltk(src/Fl_x.cxx
        "    if (Fl::e_clipboard_type == Fl::clipboard_image) {\n      if (bytesread == 0) return 0;"
        "    if (Fl::e_clipboard_type == Fl::clipboard_image) {\n      return 0;")
    patch_fltk(src/drivers/X11/Fl_X11_Window_Driver.cxx
        "    fl_alert(\"Fl_Window::make_current(), but window is not shown().\");\n" "")
    # FLTK places text by the height of the main font. Scripts that come from a
    # taller font (Arabic, Hindi, ...) would end up too low and be cut off, so
    # move them to their real baseline.
    set(show "  pango_cairo_show_layout(cairo_, pango_layout_); // 1.1O")
    patch_fltk(src/drivers/Cairo/Fl_Cairo_Graphics_Driver.cxx "${show}"
        "  cairo_translate(cairo_, 0, (fd->line_height - fd->descent - pango_layout_get_baseline(pango_layout_)) / PANGO_SCALE);\n${show}")
endif()

# ── The application ────────────────────────────────────────────────────────
add_executable(notepass WIN32 src/main.cpp src/app.cpp src/ui.cpp)
target_link_libraries(notepass PRIVATE notepass_core fltk::fltk)
target_compile_options(notepass PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/W4,-Wall;-Wextra>)
if(WIN32)
    target_sources(notepass PRIVATE assets/notepass.rc assets/notepass.manifest)
    target_link_libraries(notepass PRIVATE dwmapi)
endif()

# ── Tests ──────────────────────────────────────────────────────────────────
if(NOTEPASS_BUILD_TESTS)
    enable_testing()
    add_executable(core_tests assets/tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE notepass_core)
    add_test(NAME core_tests COMMAND core_tests)
endif()
