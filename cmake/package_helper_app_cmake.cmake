# SPDX-License-Identifier: Apache-2.0
##
# Copyright (c) 2026, Nordic Semiconductor ASA
#
# Application CMakeLists.txt preamble for package_helper.cmake.
#
# When package_helper runs as `cmake -P .../package_helper.cmake`, it does not
# configure the application project. This file replays only the lines in
# ${APPLICATION_SOURCE_DIR}/CMakeLists.txt that appear before the first
# find_package(Zephyr ...) call, so early set() / include() / if() match a
# normal build. The application's find_package(Zephyr) line is not run.
#
# Included from package_helper.cmake.

# Usage:
#   zephyr_package_helper_strip_preamble_command(<preamble_var> <command> <warning>)
#
# Internal helper. Removes every <command>(...) from the string in <preamble_var>
# (caller scope). Non-nested parentheses only. No-op if <command> is absent.
#
# preamble_var : Name of the caller variable holding preamble text (updated in place).
# command      : CMake command name, e.g. find_package or add_subdirectory.
# warning      : Full WARNING message if any call is removed.
function(zephyr_package_helper_strip_preamble_command preamble_var command warning)
  if(NOT "${${preamble_var}}" MATCHES "${command}")
    return()
  endif()

  message(WARNING "${warning}")
  string(REGEX REPLACE "[ \t\n]*${command}[ \t\n]*\\([^\\)]*\\)" "" stripped
                    "${${preamble_var}}"
  )
  set(${preamble_var} "${stripped}" PARENT_SCOPE)
endfunction()

# Usage:
#   zephyr_package_helper_sanitize_preamble(<preamble_in> <preamble_out>)
#
# Prepare preamble text for cmake_language(EVAL):
#
# - Removes find_package(...) (non-Zephyr packages before find_package(Zephyr)).
#   Zephyr is loaded by package_helper.cmake, not from the preamble.
# - Removes add_subdirectory(...) (subdirs are not configured in script mode).
#
# Each removal emits a WARNING. preamble_out receives the trimmed result.
#
# preamble_in   : CMake code string.
# preamble_out  : Caller variable name for the filtered string.
function(zephyr_package_helper_sanitize_preamble preamble_in preamble_out)
  string(STRIP "${preamble_in}" result)

  zephyr_package_helper_strip_preamble_command(result find_package
    "package_helper: find_package() for packages other than Zephyr in the "
    "application CMakeLists.txt preamble is not supported by the package_helper "
    "tool; those packages will not be loaded."
  )
  zephyr_package_helper_strip_preamble_command(result add_subdirectory
    "package_helper: add_subdirectory() in the application CMakeLists.txt preamble "
    "is not supported by the package_helper tool; subdirectory project "
    "CMakeLists.txt will not be processed."
  )

  string(STRIP "${result}" result)
  set(${preamble_out} "${result}" PARENT_SCOPE)
endfunction()

# Usage:
#   zephyr_package_helper_get_app_cmake_preamble(<application_source_dir>
#                                                <preamble_out>)
#
# Parse and sanitize preamble text. package_helper.cmake must call
# cmake_language(EVAL) on the result at script scope (not in a function), or
# variables set in the preamble are discarded when the function returns.
# preamble_out is empty when there is nothing to evaluate.
#
# application_source_dir : Application tree path (from package_helper -S).
function(zephyr_package_helper_get_app_cmake_preamble application_source_dir
         preamble_out)
  set(${preamble_out} "" PARENT_SCOPE)
  if("${application_source_dir}" STREQUAL "")
    message(FATAL_ERROR
      "zephyr_package_helper_get_app_cmake_preamble: application_source_dir is not set")
  endif()

  set(app_cmake "${application_source_dir}/CMakeLists.txt")
  if(NOT EXISTS "${app_cmake}")
    message(WARNING
      "package_helper: no CMakeLists.txt at ${app_cmake}; "
      "application CMakeLists.txt is not processed."
    )
    return()
  endif()

  file(READ "${app_cmake}" content)

  # Index of the first find_package(Zephyr ...); skip find_package(Other) before it.
  set(preamble_end -1)
  set(search_from 0)
  string(LENGTH "${content}" content_len)

  while(search_from LESS content_len)
    string(SUBSTRING "${content}" ${search_from} -1 tail)
    string(FIND "${tail}" "find_package" rel_pos)
    if(rel_pos LESS 0)
      break()
    endif()

    math(EXPR abs_pos "${search_from} + ${rel_pos}")
    string(SUBSTRING "${content}" ${abs_pos} -1 tail_at)
    if(tail_at MATCHES "^find_package[ \t\n]*\\([ \t\n]*Zephyr")
      set(preamble_end ${abs_pos})
      break()
    endif()
    math(EXPR search_from "${abs_pos} + 1")
  endwhile()

  if(preamble_end LESS 0)
    message(WARNING
      "package_helper: no find_package(Zephyr ...) in ${app_cmake}.\n"
      "Lines from that CMakeLists.txt are not executed, so set() before find_package "
      "will not apply. Pass the same settings with -D on the cmake command, use "
      "ZephyrAppConfig.cmake, or run a full cmake -S/-B configure instead."
    )
    return()
  endif()

  string(SUBSTRING "${content}" 0 ${preamble_end} preamble)
  zephyr_package_helper_sanitize_preamble("${preamble}" preamble)
  if(preamble STREQUAL "")
    return()
  endif()

  set(${preamble_out} "${preamble}" PARENT_SCOPE)
endfunction()

# Usage:
#   zephyr_package_helper_apply_app_cmake_preamble(<application_source_dir>)
#
# Parse the app CMakeLists.txt preamble and evaluate it. Implemented as a macro
# (not a function) so cmake_language(EVAL) runs in the caller's scope; a function
# would drop set() results before find_package(Zephyr).
macro(zephyr_package_helper_apply_app_cmake_preamble application_source_dir)
  zephyr_package_helper_get_app_cmake_preamble(
    "${application_source_dir}" app_preamble)
  if(NOT app_preamble STREQUAL "")
    set(saved_list_dir "${CMAKE_CURRENT_LIST_DIR}")
    set(saved_source_dir "${CMAKE_CURRENT_SOURCE_DIR}")
    set(CMAKE_CURRENT_LIST_DIR "${application_source_dir}")
    set(CMAKE_CURRENT_SOURCE_DIR "${application_source_dir}")
    cmake_language(EVAL CODE "${app_preamble}")
    set(CMAKE_CURRENT_LIST_DIR "${saved_list_dir}")
    set(CMAKE_CURRENT_SOURCE_DIR "${saved_source_dir}")
  endif()
endmacro()