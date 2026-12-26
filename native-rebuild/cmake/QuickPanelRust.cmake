# Pinned Rust 1.90.0 compiler for the no_std Quick Panel layout object (no Cargo).
include_guard(GLOBAL)

set(LUME_RUSTC "" CACHE FILEPATH "Optional rustc 1.90+ executable for the Quick Panel Rust module")

function(_lume_rust_usable rustc_bin rust_target out_var)
  set(${out_var} FALSE PARENT_SCOPE)
  if(NOT EXISTS "${rustc_bin}")
    return()
  endif()
  execute_process(
    COMMAND "${rustc_bin}" --version
    RESULT_VARIABLE ver_rc
    OUTPUT_VARIABLE ver_out
    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT ver_rc EQUAL 0 OR NOT ver_out MATCHES "rustc ([0-9]+\\.[0-9]+\\.[0-9]+)")
    return()
  endif()
  if(CMAKE_MATCH_1 VERSION_LESS "1.90.0")
    return()
  endif()
  execute_process(
    COMMAND "${rustc_bin}" --print target-libdir --target "${rust_target}"
    RESULT_VARIABLE lib_rc
    OUTPUT_VARIABLE lib_dir
    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT lib_rc EQUAL 0 OR NOT lib_dir)
    return()
  endif()
  file(TO_CMAKE_PATH "${lib_dir}" lib_dir)
  file(GLOB core_rlib "${lib_dir}/libcore-*.rlib")
  if(core_rlib)
    set(${out_var} TRUE PARENT_SCOPE)
  endif()
endfunction()

function(_lume_download_rust_archive url dest sha256)
  if(NOT EXISTS "${dest}")
    file(DOWNLOAD "${url}" "${dest}"
      EXPECTED_HASH "SHA256=${sha256}" TLS_VERIFY ON)
  endif()
  file(SHA256 "${dest}" actual_hash)
  if(NOT actual_hash STREQUAL sha256)
    message(FATAL_ERROR "Rust archive hash mismatch: ${dest}")
  endif()
endfunction()

function(lume_add_quick_panel_rust target)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Quick Panel Rust module currently targets Windows x64")
  endif()
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "lume_add_quick_panel_rust: target '${target}' does not exist")
  endif()

  set(_rust_version "1.90.0")
  set(_rust_date "2025-09-18")
  set(_rust_target "x86_64-pc-windows-msvc")
  set(_rustc_sha256 "a18b3912905f154c34a7572954dda9e9849ac6411a1e02fa390bf742f918fbcb")
  set(_std_sha256 "3b8c22f81c93c7e914369433430792bd6c06403806ae25b0b95f3cfc540a8b48")
  set(_dist_base "https://static.rust-lang.org/dist/${_rust_date}")
  set(_rustc_pkg "rustc-${_rust_version}-${_rust_target}")
  set(_std_pkg "rust-std-${_rust_version}-${_rust_target}")

  set(_rust_root "${CMAKE_CURRENT_SOURCE_DIR}/../build-artifacts/dependencies/rust-${_rust_version}")
  set(_local_rustc "${_rust_root}/bin/rustc.exe")
  set(_rustc "")

  if(LUME_RUSTC)
    _lume_rust_usable("${LUME_RUSTC}" "${_rust_target}" _override_ok)
    if(NOT _override_ok)
      message(FATAL_ERROR "LUME_RUSTC (${LUME_RUSTC}) is missing, older than 1.90.0, or lacks ${_rust_target} libcore")
    endif()
    set(_rustc "${LUME_RUSTC}")
  else()
    file(GLOB _local_core "${_rust_root}/lib/rustlib/${_rust_target}/lib/libcore-*.rlib")
    if(EXISTS "${_local_rustc}" AND _local_core)
      set(_rustc "${_local_rustc}")
    else()
      find_program(_sys_rustc NAMES rustc NO_CACHE)
      if(_sys_rustc)
        _lume_rust_usable("${_sys_rustc}" "${_rust_target}" _sys_ok)
        if(_sys_ok)
          set(_rustc "${_sys_rustc}")
        endif()
      endif()
    endif()
  endif()

  if(NOT _rustc)
    file(MAKE_DIRECTORY "${_rust_root}")
    set(_rustc_tar "${_rust_root}/${_rustc_pkg}.tar.xz")
    set(_std_tar "${_rust_root}/${_std_pkg}.tar.xz")
    _lume_download_rust_archive("${_dist_base}/${_rustc_pkg}.tar.xz" "${_rustc_tar}" "${_rustc_sha256}")
    _lume_download_rust_archive("${_dist_base}/${_std_pkg}.tar.xz" "${_std_tar}" "${_std_sha256}")

    set(_stage "${_rust_root}/_extract")
    file(REMOVE_RECURSE "${_stage}")
    file(MAKE_DIRECTORY "${_stage}")
    file(ARCHIVE_EXTRACT INPUT "${_rustc_tar}" DESTINATION "${_stage}")
    file(ARCHIVE_EXTRACT INPUT "${_std_tar}" DESTINATION "${_stage}")
    file(COPY
      "${_stage}/${_rustc_pkg}/rustc/bin"
      "${_stage}/${_rustc_pkg}/rustc/lib"
      DESTINATION "${_rust_root}")
    file(COPY
      "${_stage}/${_std_pkg}/rust-std-${_rust_target}/lib"
      DESTINATION "${_rust_root}")
    file(REMOVE_RECURSE "${_stage}")

    file(GLOB _local_core "${_rust_root}/lib/rustlib/${_rust_target}/lib/libcore-*.rlib")
    if(NOT EXISTS "${_local_rustc}" OR NOT _local_core)
      message(FATAL_ERROR "Failed to extract pinned Rust ${_rust_version} toolchain into ${_rust_root}")
    endif()
    set(_rustc "${_local_rustc}")
  endif()

  set(_rust_dir "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/control_center/rust")
  set(_quick_rs "${_rust_dir}/quick.rs")
  set(_geom_rs "${_rust_dir}/geom.rs")
  set(_obj "${CMAKE_CURRENT_BINARY_DIR}/quick_panel_rust.obj")

  get_source_file_property(_obj_defined "${_obj}" GENERATED)
  if(NOT _obj_defined)
    add_custom_command(
      OUTPUT "${_obj}"
      COMMAND "${_rustc}"
        --edition=2021
        --crate-type=lib
        --emit=obj
        -C panic=abort
        -C opt-level=3
        -C codegen-units=1
        --target "${_rust_target}"
        -o "${_obj}"
        "${_quick_rs}"
      DEPENDS "${_quick_rs}" "${_geom_rs}"
      COMMENT "Compiling Quick Panel Rust module"
      VERBATIM)
    set_source_files_properties("${_obj}" PROPERTIES
      EXTERNAL_OBJECT TRUE
      GENERATED TRUE)
  endif()
  target_sources("${target}" PRIVATE "${_obj}")
endfunction()
