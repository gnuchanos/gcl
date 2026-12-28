cmake_minimum_required(VERSION 3.20)
project(GCL LANGUAGES C)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(CTest)
option(GCL_GRAPHICS "Build Raylib modules and IDE" ON)
option(GCL_BOX3D "Build Box3D module" ON)
option(GCL_FETCH_DEPS "Download missing graphics dependencies" ON)
if(UNIX AND NOT APPLE)
    add_compile_definitions(_POSIX_C_SOURCE=200809L)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Library")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
if(APPLE)
    set(CMAKE_BUILD_RPATH "@loader_path")
    set(CMAKE_INSTALL_RPATH "@loader_path")
else()
    set(CMAKE_BUILD_RPATH "$ORIGIN")
    set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()
include_directories(src/include src/build src/SharedPipeline src/GCL/SimpleRunner src/Modules src/embed src/ide src/complete)

# Convert assets to C arrays at configure time without an external interpreter.
function(gcl_embed input symbol output)
    file(READ "${input}" bytes HEX)
    string(REGEX REPLACE "(..)" [=[0x\1,]=] bytes "${bytes}")
    string(REPEAT "0x[0-9a-f][0-9a-f]," 16 row_pattern)
    string(REGEX REPLACE "(${row_pattern})" "\\1\n" bytes "${bytes}")
    file(WRITE "${output}" "const unsigned char ${symbol}[] = {${bytes}};
const unsigned int ${symbol}_size = sizeof(${symbol});
")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
endfunction()
gcl_embed("${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png" gcl_embed_icon_png "${CMAKE_BINARY_DIR}/icon_data.c")
set(GCL_CORE
    src/build/gcbundle_reader.c
    src/build/gcbundle_pack.c
    src/build/gcbundle_build.c
    src/build/gcl_build.c
    src/SharedPipeline/gcl_error.c
    src/SharedPipeline/gcl_source.c
    src/SharedPipeline/gcl_diag.c
    src/SharedPipeline/gcl_lexer.c
    src/SharedPipeline/gcl_parser.c
    src/SharedPipeline/gcl_semantic.c
    src/SharedPipeline/gcl_native_types.c
    src/GCL/SimpleRunner/gcl_runner.c
    src/GCL/SimpleRunner/gcl_value_types.c
    src/GCL/SimpleRunner/gcl_simple_runner.c
    src/GCL/SimpleRunner/gcl_terminal.c
    src/gcl_os.c
    src/gcl_icon.c
    src/Modules/gcl_legacy.c
    src/gcl_main.c
)
add_executable(gcl ${GCL_CORE} "${CMAKE_BINARY_DIR}/icon_data.c")
if(WIN32 AND MINGW)
    get_filename_component(GCL_MINGW_BIN_DIR "${CMAKE_C_COMPILER}" DIRECTORY)
    find_file(GCL_QUADMATH_DLL NAMES libquadmath-0.dll
        PATHS "${GCL_MINGW_BIN_DIR}" NO_DEFAULT_PATH)
    # Ship shared MinGW runtime dependencies beside the exported executable.
    set(GCL_MINGW_RUNTIME_DLLS "")
    foreach(runtime_name libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll
                         libquadmath-0.dll libgfortran-5.dll libssp-0.dll libgomp-1.dll)
        if(EXISTS "${GCL_MINGW_BIN_DIR}/${runtime_name}")
            list(APPEND GCL_MINGW_RUNTIME_DLLS "${GCL_MINGW_BIN_DIR}/${runtime_name}")
        endif()
    endforeach()
    if(GCL_QUADMATH_DLL)
        list(APPEND GCL_MINGW_RUNTIME_DLLS "${GCL_QUADMATH_DLL}")
        list(REMOVE_DUPLICATES GCL_MINGW_RUNTIME_DLLS)
        add_custom_command(TARGET gcl POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${GCL_QUADMATH_DLL}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/libquadmath-0.dll")
    endif()
endif()
if(EMSCRIPTEN)
    set_target_properties(gcl PROPERTIES SUFFIX ".js")
    target_link_options(gcl PRIVATE
        "-sMAIN_MODULE=1"
        "-sFORCE_FILESYSTEM=1"
        "-sEXPORTED_RUNTIME_METHODS=FS,ccall"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sASYNCIFY=1"
        "-sSTACK_SIZE=2097152")
endif()
target_link_libraries(gcl PRIVATE ${CMAKE_DL_LIBS})
if(UNIX AND NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(gcl PRIVATE Threads::Threads)
endif()
if(UNIX)
    target_link_libraries(gcl PRIVATE m)
endif()
if(WIN32)
    target_link_libraries(gcl PRIVATE winmm gdi32 opengl32 user32 shell32 comdlg32 ole32)
endif()
if(MINGW)
    target_link_options(gcl PRIVATE "-Wl,--stack,67108864")
endif()
function(gcl_module name source)
    if(EMSCRIPTEN)
        # Browser modules share one WebAssembly instance and one Raylib state.
        add_library(${name} OBJECT ${source})
        target_sources(gcl PRIVATE $<TARGET_OBJECTS:${name}>)
    else()
        add_library(${name} SHARED ${source})
    endif()
    if(APPLE)
        set(module_rpath "@loader_path")
    else()
        set(module_rpath "$ORIGIN")
    endif()

    set_target_properties(${name} PROPERTIES PREFIX "" BUILD_RPATH "${module_rpath}" INSTALL_RPATH "${module_rpath}")
    if(WIN32)
        set_target_properties(${name} PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Library")
    else()
        target_link_libraries(${name} PRIVATE m ${CMAKE_DL_LIBS})
    endif()
endfunction()
gcl_module(Math src/Modules/gcl_math.c)
gcl_module(Stdio src/Modules/gcl_stdio.c)

if(GCL_GRAPHICS)
    if(EMSCRIPTEN)
        set(platform browser)
    elseif(WIN32)
        set(platform windows)
    else()
        set(platform gnuLinux)
    endif()
    set(GCL_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/_temp/${platform}" CACHE PATH "Directory containing Raylib, Raygui and Box3D sources")
    include(FetchContent)
    function(gcl_dependency name url revision marker)
        if(EXISTS "${GCL_DEPS}/${name}/${marker}")
            return()
        endif()
        if(NOT GCL_FETCH_DEPS)
            message(FATAL_ERROR "Missing ${name} in ${GCL_DEPS}")
        endif()
        FetchContent_Declare(gcl_dep_${name}
            GIT_REPOSITORY "${url}" GIT_TAG "${revision}"
            SOURCE_DIR "${GCL_DEPS}/${name}" SOURCE_SUBDIR _gcl_no_cmake)
        FetchContent_MakeAvailable(gcl_dep_${name})
    endfunction()
    gcl_dependency(Raylib https://github.com/raysan5/raylib.git 1c13640a68b27d78cf215235d8da779eea9d6715 src/raylib.h)
    gcl_dependency(Raygui https://github.com/raysan5/raygui.git 2a3c4790c6a887075ee192e44892916ed210c2e6 src/raygui.h)
    if(GCL_BOX3D)
        gcl_dependency(Box3D https://github.com/erincatto/box3d.git 8441b4a06d6d09dcfb0b0f704df4d847d1437b92 include/box3d/box3d.h)
    endif()
    set(RAYLIB_SRC "${GCL_DEPS}/Raylib/src")
    set(RAYGUI_SRC "${GCL_DEPS}/Raygui/src")
    if(NOT EXISTS "${RAYLIB_SRC}/raylib.h" OR NOT EXISTS "${RAYGUI_SRC}/raygui.h")
        message(FATAL_ERROR "Set GCL_DEPS to a directory containing Raylib and Raygui source trees.")
    endif()
    # A supplied static library can be reused. Otherwise build upstream raylib.
    set(GCL_RAYLIB_ARCHIVE "" CACHE FILEPATH "Optional position-independent raylib static archive")
    if(GCL_RAYLIB_ARCHIVE)
        add_library(gcl_raylib_core STATIC IMPORTED)
        set_target_properties(gcl_raylib_core PROPERTIES IMPORTED_LOCATION "${GCL_RAYLIB_ARCHIVE}" INTERFACE_INCLUDE_DIRECTORIES "${RAYLIB_SRC}")
    else()
        if(EMSCRIPTEN)
            set(PLATFORM Web CACHE STRING "Raylib platform" FORCE)
        endif()
        set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${GCL_DEPS}/Raylib" "${CMAKE_BINARY_DIR}/raylib" EXCLUDE_FROM_ALL)
        add_library(gcl_raylib_core ALIAS raylib)
    endif()
    if(EMSCRIPTEN)
        set(GCL_GRAPHICS_LIBS m)
    elseif(WIN32)
        set(GCL_GRAPHICS_LIBS winmm gdi32 opengl32 user32 shell32 ole32 comdlg32)
    elseif(APPLE)
        find_package(OpenGL REQUIRED)
        find_package(Threads REQUIRED)
        set(GCL_GRAPHICS_LIBS OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS} m)
    else()
        find_package(OpenGL REQUIRED)
        find_package(X11 REQUIRED)
        find_package(Threads REQUIRED)
        set(GCL_GRAPHICS_LIBS OpenGL::GL X11::X11 Threads::Threads ${CMAKE_DL_LIBS} m rt)
    endif()
    include_directories("${RAYLIB_SRC}" "${RAYLIB_SRC}/external/glfw/include" "${RAYGUI_SRC}")
    gcl_module(Raylib src/Modules/gcl_raylib.c)
    target_link_libraries(Raylib PRIVATE gcl_raylib_core ${GCL_GRAPHICS_LIBS})
    if(EMSCRIPTEN)
        target_compile_definitions(gcl PRIVATE GCL_BROWSER_GRAPHICS=1)
        target_link_libraries(gcl PRIVATE gcl_raylib_core ${GCL_GRAPHICS_LIBS})
    endif()
    if(UNIX)
        set_target_properties(Raylib PROPERTIES NO_SONAME OFF)
    elseif(MINGW)
        target_link_options(Raylib PRIVATE "-Wl,--export-all-symbols")
    endif()
    if(NOT EMSCRIPTEN)
        target_sources(gcl PRIVATE src/Modules/gcl_ui_editor.c src/Modules/gcl_ui_layout.c)
        target_compile_definitions(gcl PRIVATE GCL_UI_EDITOR=1)
        target_link_libraries(gcl PRIVATE gcl_raylib_core ${GCL_GRAPHICS_LIBS})
    endif()
    gcl_module(Raygui src/Modules/gcl_raygui.c)
    target_compile_definitions(Raygui PRIVATE RAYGUI_IMPLEMENTATION)
    target_link_libraries(Raygui PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibFPS src/Modules/gcl_raylib_fps.c)
    target_link_libraries(RaylibFPS PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibSimpleCollision src/Modules/gcl_SimpleCollision.c)
    target_link_libraries(RaylibSimpleCollision PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibSimpleMesh src/Modules/gcl_SimpleMesh.c)
    target_link_libraries(RaylibSimpleMesh PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibShader src/Modules/gcl_Shader.c)
    target_link_libraries(RaylibShader PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibSimpleLight src/Modules/gcl_SimpleLight.c)
    target_link_libraries(RaylibSimpleLight PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibSkybox src/Modules/gcl_skybox.c)
    target_link_libraries(RaylibSkybox PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibFOG src/Modules/gcl_fog.c)
    target_link_libraries(RaylibFOG PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibSimpleWater src/Modules/gcl_SimpleWater.c)
    target_link_libraries(RaylibSimpleWater PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    gcl_module(RaylibRender src/Modules/gcl_Render.c)
    target_link_libraries(RaylibRender PRIVATE Raylib ${GCL_GRAPHICS_LIBS})

    gcl_module(Voxel src/Modules/gcl_voxel.c)
    target_link_libraries(Voxel PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    if(GCL_BOX3D)
        if(NOT EXISTS "${GCL_DEPS}/Box3D/include/box3d/box3d.h")
            message(FATAL_ERROR "Box3D sources missing. Set GCL_BOX3D=OFF to omit this module.")
        endif()
        file(GLOB box_sources CONFIGURE_DEPENDS "${GCL_DEPS}/Box3D/src/*.c")
        gcl_module(Box3D "src/Modules/gcl_box3d.c;${box_sources}")
        if(EMSCRIPTEN)
            target_compile_definitions(gcl PRIVATE GCL_BROWSER_BOX3D=1)
        endif()
        set_property(TARGET Box3D PROPERTY C_STANDARD 17)
        target_include_directories(Box3D PRIVATE "${GCL_DEPS}/Box3D/include" "${GCL_DEPS}/Box3D/src")
        target_link_libraries(Box3D PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
    endif()
    # The browser export template ships only the runtime modules; the desktop
    # IDE depends on native process and file-dialog APIs unavailable in WASM.
    if(NOT EMSCRIPTEN)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Roboto-Regular.ttf")
            gcl_embed("${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Roboto-Regular.ttf" gcl_embed_ui_font_ttf "${CMAKE_BINARY_DIR}/font_data.c")
        else()
            file(WRITE "${CMAKE_BINARY_DIR}/font_data.c"
                "#define gcl_embed_freemono_ttf gcl_embed_ui_font_ttf\n#define gcl_embed_freemono_ttf_size gcl_embed_ui_font_ttf_size\n")
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/embed_freemono.c" font_source)
            file(APPEND "${CMAKE_BINARY_DIR}/font_data.c" "${font_source}")
        endif()
        add_library(ide SHARED
        src/ide/ide_buffer.c
        src/ide/ide_font.c
        src/ide/ide_fs_tree.c
        src/ide/ide_editor.c
        src/ide/ide_clipboard.c
        src/ide/ide_widgets.c
        src/ide/ide_clip.c
        src/ide/ide_project.c
        src/ide/ide_export.c
        src/ide/ide_menu.c
        src/ide/ide_main.c
        src/ide/ide_new_project.c
        src/ide/ide_proc.c
        src/ide/ide_ui_editor.c
        src/ide/ide_native_dialog.c
        src/ide/ide_settings.c
        src/ide/gcl_settings_panel.c
        src/ide/gcl_lsp_scan.c
        src/ide/ide_complete_ui.c
        src/complete/gcl_complete.c
        src/complete/complete_context.c
        src/complete/complete_scope.c
        src/complete/complete_type.c
        src/SharedPipeline/gcl_native_types.c
        src/SharedPipeline/gcl_lexer.c src/SharedPipeline/gcl_parser.c
        src/SharedPipeline/gcl_error.c src/SharedPipeline/gcl_diag.c
        src/SharedPipeline/gcl_source.c src/SharedPipeline/gcl_semantic.c
        src/complete/complete_native.c
        src/complete/complete_native_db.c
        src/complete/complete_project.c
        src/complete/complete_rank.c
        src/complete/complete_index.c
        src/complete/complete_diag.c
        src/build/gcbundle_reader.c
        src/build/gcbundle_pack.c
        src/build/gcbundle_build.c
        src/build/gcl_build.c
        src/gcl_os.c
        src/gcl_icon.c
            "${CMAKE_BINARY_DIR}/font_data.c" "${CMAKE_BINARY_DIR}/icon_data.c")
        set_target_properties(ide PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Programs" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Programs")
        target_link_libraries(ide PRIVATE gcl_raylib_core ${GCL_GRAPHICS_LIBS})
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/bin/assets/docs")
        foreach(asset bg.png logo.png)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/${asset}")
                configure_file("assets/${asset}" "bin/assets/${asset}" COPYONLY)
            endif()
        endforeach()
        configure_file(src/ide/docs/gcl.txt bin/assets/docs/gcl.txt COPYONLY)
    endif()
endif()
if(BUILD_TESTING)
    add_executable(test_ui_layout src/tests/test_ui_layout.c src/Modules/gcl_ui_layout.c)
    add_test(NAME ui_editor_regressions COMMAND "${CMAKE_COMMAND}"
        "-DGENERATOR=$<TARGET_FILE:test_ui_layout>" "-DGCL=$<TARGET_FILE:gcl>"
        "-DGRAPHICS=${GCL_GRAPHICS}" "-DTEST_DIR=${CMAKE_BINARY_DIR}/ui-editor-test"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/ui_editor.cmake")
    set(GCL_TEST_WORK "${CMAKE_BINARY_DIR}/test-work")
    file(MAKE_DIRECTORY "${GCL_TEST_WORK}/src/tests")
    add_executable(test_parser src/tests/test_parser.c src/SharedPipeline/gcl_lexer.c src/SharedPipeline/gcl_parser.c src/SharedPipeline/gcl_error.c src/SharedPipeline/gcl_diag.c src/SharedPipeline/gcl_source.c)
    add_executable(test_complete src/tests/test_complete.c
        src/complete/gcl_complete.c src/complete/complete_context.c src/complete/complete_scope.c
        src/complete/complete_type.c src/SharedPipeline/gcl_native_types.c src/complete/complete_native.c
        src/SharedPipeline/gcl_lexer.c src/SharedPipeline/gcl_parser.c src/SharedPipeline/gcl_error.c
        src/SharedPipeline/gcl_diag.c src/SharedPipeline/gcl_source.c src/SharedPipeline/gcl_semantic.c
        src/complete/complete_native_db.c src/complete/complete_project.c src/complete/complete_rank.c
        src/complete/complete_index.c src/complete/complete_diag.c)
    add_executable(test_gcbundle_paths src/tests/test_gcbundle_paths.c src/build/gcbundle_reader.c)
    add_executable(test_shared_state src/tests/test_shared_state.c)
    foreach(test test_parser test_complete test_gcbundle_paths test_shared_state)
        if(UNIX)
            target_link_libraries(${test} PRIVATE m ${CMAKE_DL_LIBS})
        endif()
        add_test(NAME ${test} COMMAND ${test})
        set_tests_properties(${test} PROPERTIES WORKING_DIRECTORY "${GCL_TEST_WORK}")
    endforeach()
    set(GCL_TEST_CORE ${GCL_CORE})
    list(REMOVE_ITEM GCL_TEST_CORE src/gcl_main.c)
    add_executable(test_build_safety src/tests/test_build_safety.c ${GCL_TEST_CORE} "${CMAKE_BINARY_DIR}/icon_data.c")
    target_link_libraries(test_build_safety PRIVATE ${CMAKE_DL_LIBS})
    if(UNIX AND NOT EMSCRIPTEN)
        target_link_libraries(test_build_safety PRIVATE Threads::Threads)
    endif()
    if(WIN32)
        target_link_libraries(test_build_safety PRIVATE winmm gdi32 opengl32 user32 shell32 comdlg32 ole32)
    endif()
    if(UNIX)
        target_link_libraries(test_build_safety PRIVATE m)
    endif()
    add_test(NAME test_build_safety COMMAND test_build_safety)
    set_tests_properties(test_build_safety PROPERTIES WORKING_DIRECTORY "${GCL_TEST_WORK}")
    add_test(NAME semantic_regressions COMMAND "${CMAKE_COMMAND}" "-DGCL=$<TARGET_FILE:gcl>" "-DTEST_DIR=${CMAKE_BINARY_DIR}/semantic" -P "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/semantic.cmake")
    add_test(NAME pipeline_regressions COMMAND "${CMAKE_COMMAND}" "-DGCL=$<TARGET_FILE:gcl>" "-DTEST_DIR=${CMAKE_BINARY_DIR}/pipeline" -P "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/pipeline.cmake")
    if(WIN32 AND NOT GCL_QUADMATH_DLL)
        set(GCL_SKIP_FLOAT128_TEST TRUE)
    else()
        set(GCL_SKIP_FLOAT128_TEST FALSE)
    endif()
    add_test(NAME precision_regressions COMMAND "${CMAKE_COMMAND}" "-DGCL=$<TARGET_FILE:gcl>" "-DTEST_DIR=${CMAKE_BINARY_DIR}/precision" "-DSKIP_FLOAT128=${GCL_SKIP_FLOAT128_TEST}" -P "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/precision.cmake")
    if(GCL_GRAPHICS AND NOT EMSCRIPTEN)
        add_executable(test_ide_clip src/tests/test_ide_clip.c src/ide/ide_clip.c)
        if(UNIX)
            target_link_libraries(test_ide_clip PRIVATE m)
        endif()
        add_test(NAME ide_clip_layout COMMAND test_ide_clip)
    endif()
    if(GCL_GRAPHICS)
        add_executable(test_ide_proc src/tests/test_ide_proc.c src/ide/ide_proc.c)
        if(UNIX)
            target_link_libraries(test_ide_proc PRIVATE m)
        endif()
        add_test(NAME ide_process COMMAND test_ide_proc)
        add_executable(test_voxel src/tests/test_voxel.c)
        if(WIN32)
            set_target_properties(test_voxel PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Library")
        endif()
        target_link_libraries(test_voxel PRIVATE Raylib ${GCL_GRAPHICS_LIBS})
        if(MSVC)
            target_compile_options(test_voxel PRIVATE /UNDEBUG)
        else()
            target_compile_options(test_voxel PRIVATE -UNDEBUG)
        endif()
        add_test(NAME voxel COMMAND test_voxel "${CMAKE_BINARY_DIR}/voxel-test-world.bin")
    endif()
    if(UNIX AND GCL_GRAPHICS)
        add_test(NAME native_crash COMMAND "${CMAKE_COMMAND}" -E env "GCL_BIN=$<TARGET_FILE:gcl>" sh "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/test_native_crash.sh")
    endif()
    add_test(NAME gcl_golden COMMAND "${CMAKE_COMMAND}" "-DGCL=$<TARGET_FILE:gcl>" "-DTEST_DIR=${CMAKE_BINARY_DIR}/golden" -P "${CMAKE_CURRENT_SOURCE_DIR}/src/tests/golden.cmake")
endif()

# Preserve the runtime directory layout expected by the GCL loader.
install(TARGETS gcl RUNTIME DESTINATION .)
if(GCL_MINGW_RUNTIME_DLLS)
    install(FILES ${GCL_MINGW_RUNTIME_DLLS} DESTINATION .)
endif()
if(EMSCRIPTEN)
    install(FILES "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/gcl.wasm" DESTINATION .)
    install(FILES templates/browser/index.html DESTINATION .)
endif()
if(EMSCRIPTEN)
    # The modules are linked into gcl.wasm, so the manifest records the ABI.
    set(browser_manifest "${CMAKE_BINARY_DIR}/browser-modules.txt")
    file(WRITE "${browser_manifest}" "gcl-browser-builtins-v1\n")
    install(FILES "${browser_manifest}" DESTINATION Library)
else()
    set(native_template_modules Math Stdio)
    install(TARGETS Math Stdio
        RUNTIME DESTINATION Library LIBRARY DESTINATION Library ARCHIVE DESTINATION Library)
    if(GCL_GRAPHICS)
        set(graphics_targets Raylib Raygui RaylibFPS RaylibSimpleCollision RaylibSimpleMesh
            RaylibShader RaylibSimpleLight RaylibSkybox RaylibFOG RaylibSimpleWater RaylibRender Voxel)
        if(TARGET Box3D)
            list(APPEND graphics_targets Box3D)
        endif()
        list(APPEND native_template_modules ${graphics_targets})
        install(TARGETS ${graphics_targets}
            RUNTIME DESTINATION Library LIBRARY DESTINATION Library ARCHIVE DESTINATION Library)
        if(TARGET ide)
            install(TARGETS ide RUNTIME DESTINATION Programs LIBRARY DESTINATION Programs)
        endif()
    endif()
endif()
if(NOT EMSCRIPTEN)
    if(WIN32)
        set(native_extension dll)
    elseif(APPLE)
        set(native_extension dylib)
    else()
        set(native_extension so)
    endif()
    set(native_manifest "${CMAKE_BINARY_DIR}/native-modules.txt")
    file(WRITE "${native_manifest}" "gcl-native-template-v1\n")
    foreach(module IN LISTS native_template_modules)
        file(APPEND "${native_manifest}" "${module}.${native_extension}\n")
    endforeach()
    install(FILES "${native_manifest}" DESTINATION Library)
endif()
if(GCL_GRAPHICS)
    install(FILES src/ide/docs/gcl.txt DESTINATION assets/docs)
    foreach(asset bg.png logo.png)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/${asset}")
            install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/${asset}" DESTINATION assets)
        endif()
    endforeach()
endif()

install(FILES src/build/gcl_build.h src/build/gcbundle.h
    DESTINATION include/gcl)
install(FILES src/build/BUILD_API.md
    DESTINATION share/doc/gcl)
