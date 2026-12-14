cmake_minimum_required(VERSION 3.10)
project(udonge C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_FLAGS_RELEASE "-O2 -ffast-math -g0 -ffunction-sections -fdata-sections")

set(VITA_APP_NAME "Interspecies Cave")
set(VITA_TITLEID  "UDONGCAVE")
set(VITA_VERSION  "01.04")

include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

add_executable(udonge.elf
    source/main.c
    source/game.c
    source/pack.c
    source/gfx.c
    source/input.c
    source/audio.c
    source/plugins.c
)
target_include_directories(udonge.elf PRIVATE source)
target_link_libraries(udonge.elf
    vitaGL
    vitashark
    SceShaccCg_stub
    SceShaccCgExt
    SceGxm_stub
    SceKernelDmacMgr_stub
    SceAppMgr_stub
    taihen_stub
    mathneon
    m
    SceDisplay_stub
    SceCtrl_stub
    SceAudio_stub
    SceKernelThreadMgr_stub
    SceCommonDialog_stub
    SceProcessmgr_stub
    SceRtc_stub
    ScePower_stub
    SceSysmodule_stub
    SceAppUtil_stub
    stdc++
)

# vita-elf-create has a size-dependent heap bug on large executables.  Drop
# unreachable code and reserve the SCE metadata gap explicitly.  Both are
# build-only changes and do not affect the game logic.
target_link_options(udonge.elf PRIVATE
    "-Wl,--gc-sections"
    "-Wl,--defsym=__sce_headroom=0x10000"
)

vita_create_self(eboot.bin udonge.elf)

# Package manually instead of via vita_create_vpk: that macro does not quote
# source paths, and this project lives under a directory with a space in it.
set(VITA_ASSETS
    sce_sys/icon0.png
    sce_sys/pic0.png
    sce_sys/livearea/contents/template.xml
    sce_sys/livearea/contents/bg0.png
    sce_sys/livearea/contents/startup.png
    sce_sys/livearea/contents/icon0.png
    sce_sys/fate_font.png
    sce_sys/version.png
    sce_sys/credits_ed_4.png
    sce_sys/splash_port_credit.png
    sce_sys/intro/splash_port.rgb
    sce_sys/intro/splash_pool_1.rgb
    sce_sys/intro/splash_pool_2.rgb
    sce_sys/intro/splash_pool_3.rgb
    sce_sys/intro/splash_pool_4.rgb
    sce_sys/intro/splash_pool_5.rgb
    sce_sys/intro/splash_pool_6.rgb
    sce_sys/intro/splash_pool_7.rgb
    sce_sys/intro/splash_pool_8.rgb
    sce_sys/fade.rgb
)
set(VITA_PLUGINS_DOC "${CMAKE_CURRENT_SOURCE_DIR}/../PLUGINS.txt")
set(VITA_SFO "${CMAKE_CURRENT_BINARY_DIR}/param.sfo")
add_custom_command(OUTPUT ${VITA_SFO}
    COMMAND ${VITA_MKSFOEX} -s APP_VER=${VITA_VERSION} -s TITLE_ID=${VITA_TITLEID}
            -d ATTRIBUTE2=12 -d PARENTAL_LEVEL=9
            "${VITA_APP_NAME}" ${VITA_SFO}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
    COMMENT "Generating param.sfo"
    VERBATIM
)
set(VITA_VPK_ARGS)
foreach(asset ${VITA_ASSETS})
    list(APPEND VITA_VPK_ARGS -a "${CMAKE_CURRENT_SOURCE_DIR}/${asset}=${asset}")
endforeach()
list(APPEND VITA_VPK_ARGS -a "${VITA_PLUGINS_DOC}=sce_sys/PLUGINS.txt")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/UDONGCAVE.vpk
    COMMAND ${VITA_PACK_VPK} ${VITA_VPK_ARGS}
            -s ${VITA_SFO} -b ${CMAKE_CURRENT_BINARY_DIR}/eboot.bin
            ${CMAKE_CURRENT_BINARY_DIR}/UDONGCAVE.vpk
    DEPENDS eboot.bin ${VITA_SFO} ${VITA_ASSETS} ${VITA_PLUGINS_DOC}
    COMMENT "Building UDONGCAVE.vpk"
    VERBATIM
)
add_custom_target(vpk ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/UDONGCAVE.vpk)

