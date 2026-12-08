set(HARMONY_ENTRY_DIR "${CMAKE_CURRENT_LIST_DIR}/qmclient/entry")
set(HARMONY_LIB_DIR "${HARMONY_ENTRY_DIR}/libs/${OHOS_ARCH}")
set(HARMONY_RAW_ENGINE_DIR "${HARMONY_ENTRY_DIR}/src/main/resources/rawfile/engine")
set(HARMONY_SDL_LIB "${PROJECT_SOURCE_DIR}/ddnet-libs/sdl/harmonyos/libarm64/libSDL3.so")

execute_process(
  COMMAND "${CMAKE_CXX_COMPILER}" "--target=${CMAKE_CXX_COMPILER_TARGET}" --print-file-name=libc++_shared.so
  OUTPUT_VARIABLE HARMONY_LIBCXX
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE HARMONY_LIBCXX_RESULT
)
if(NOT HARMONY_LIBCXX_RESULT EQUAL 0 OR NOT IS_ABSOLUTE "${HARMONY_LIBCXX}" OR NOT EXISTS "${HARMONY_LIBCXX}")
  message(FATAL_ERROR "Could not find libc++_shared.so for ${CMAKE_CXX_COMPILER_TARGET}")
endif()
if(NOT EXISTS "${HARMONY_SDL_LIB}")
  message(FATAL_ERROR "Missing SDL3 HarmonyOS library: ${HARMONY_SDL_LIB}")
endif()

add_custom_target(harmony-stage-client
  COMMAND ${CMAKE_COMMAND} -E make_directory "${HARMONY_LIB_DIR}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${HARMONY_RAW_ENGINE_DIR}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:game-client>" "${HARMONY_LIB_DIR}/libmain.so"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${HARMONY_SDL_LIB}" "${HARMONY_LIB_DIR}/libSDL3.so"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${HARMONY_SDL_LIB}" "${HARMONY_LIB_DIR}/libSDL3.so.0"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${HARMONY_LIBCXX}" "${HARMONY_LIB_DIR}/libc++_shared.so"
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${PROJECT_BINARY_DIR}/data" "${HARMONY_RAW_ENGINE_DIR}/data"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${PROJECT_SOURCE_DIR}/storage.cfg" "${HARMONY_RAW_ENGINE_DIR}/storage.cfg"
  DEPENDS game-client
  VERBATIM
)
