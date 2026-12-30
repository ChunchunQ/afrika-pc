# The port's own part of the exe: -DPORT_EXTENSIONS=<this file> (tools/prepare.py)
set(P "${CMAKE_CURRENT_LIST_DIR}")
set(S "${P}/afrika/afrika.cpp" "${P}/afrika/meshes.cpp" "${P}/afrika/photographs.cpp" "${P}/afrika/buttons.cpp"
      "${P}/afrika/look.cpp" "${P}/afrika/prompts.cpp" "${P}/input/kbm.cpp"
      "${P}/offline/offline.cpp" "${P}/offline/crash.cpp" "${P}/offline/cpu_check.cpp" "${P}/offline/guest_jump.cpp" "${P}/offline/ppu_math.cpp")
target_sources(${PORT_TARGET} PRIVATE ${S})
target_include_directories(${PORT_TARGET} PRIVATE "${PS3RECOMP_DIR}")
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set_source_files_properties(${S} PROPERTIES COMPILE_OPTIONS "/EHsc;/utf-8")
endif()
set_source_files_properties("${P}/offline/ppu_math.cpp" PROPERTIES COMPILE_OPTIONS "/EHsc;-O2;-march=x86-64-v3")
target_link_libraries(${PORT_TARGET} PRIVATE d3d12 d3dcompiler winmm advapi32)
if(WIN32)
    set_target_properties(${PORT_TARGET} PROPERTIES WIN32_EXECUTABLE ON)
    target_link_options(${PORT_TARGET} PRIVATE "LINKER:/ENTRY:mainCRTStartup")   # no console window; what a .bat redirects still arrives
endif()
