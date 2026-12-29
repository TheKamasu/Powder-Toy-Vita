cmake_minimum_required(VERSION 3.16)

## Подключение Vita toolchain до project() - шаблон vitasdk/samples/hello_world
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(powdertoy_vita C)

## Макросы vita_create_self / vita_create_vpk, после project()
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "Powder Toy Vita")
set(VITA_TITLEID  "PWDR00001") # ровно 9 символов
set(VITA_VERSION  "01.00")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -O3 -flto -std=gnu11")
add_link_options(-flto) # LTO: сим+рендер в одних руках у компилятора
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d PARENTAL_LEVEL=1")

add_executable(${PROJECT_NAME}
  main.c
  sim.c
  render.c
  materials.c
)

## Библиотеки vitaGL взяты из samples/immediate_mode_texture/Makefile
## в репозитории Rinnegatamante/vitaGL (список -lvitaGL -lSce..._stub).
target_link_libraries(${PROJECT_NAME}
  vitaGL
  SceCtrl_stub
  SceTouch_stub
  SceDisplay_stub
  SceGxm_stub
  vitashark
  SceShaccCgExt
  SceShaccCg_stub
  taihen_stub
  SceCommonDialog_stub
  SceAppUtil_stub
  SceAppMgr_stub
  SceSysmodule_stub
  ScePower_stub
  SceKernelDmacMgr_stub
  SceLibKernel_stub
  mathneon
  m
  stdc++
)

vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME})

vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} ${PROJECT_NAME}.self
  VERSION ${VITA_VERSION}
  NAME    ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
)
