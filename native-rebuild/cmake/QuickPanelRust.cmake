# Pinned Rust 1.90.0 + Cargo toolchain for the halodesk_smooth Quick Panel staticlib.
include_guard(GLOBAL)

set(LUME_RUSTC "" CACHE FILEPATH "Optional rustc 1.90+ executable for the Quick Panel Rust crate")
set(LUME_CARGO "" CACHE FILEPATH "Optional cargo 1.90+ executable paired with LUME_RUSTC")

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

function(_lume_cargo_usable cargo_bin out_var)
  set(${out_var} FALSE PARENT_SCOPE)
  if(NOT EXISTS "${cargo_bin}")
    return()
  endif()
  execute_process(
    COMMAND "${cargo_bin}" --version
    RESULT_VARIABLE ver_rc
    OUTPUT_VARIABLE ver_out
    ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT ver_rc EQUAL 0 OR NOT ver_out MATCHES "cargo ([0-9]+\\.[0-9]+\\.[0-9]+)")
    return()
  endif()
  if(NOT CMAKE_MATCH_1 VERSION_LESS "1.90.0")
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
    message(FATAL_ERROR "Quick Panel Rust crate currently targets Windows x64")
  endif()
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "lume_add_quick_panel_rust: target '${target}' does not exist")
  endif()

  set(_rust_version "1.90.0")
  set(_rust_date "2025-09-18")
  set(_rust_target "x86_64-pc-windows-msvc")
  set(_rustc_sha256 "a18b3912905f154c34a7572954dda9e9849ac6411a1e02fa390bf742f918fbcb")
  set(_std_sha256 "3b8c22f81c93c7e914369433430792bd6c06403806ae25b0b95f3cfc540a8b48")
  set(_cargo_sha256 "a238d6a87cb0935e4f1bf0b4d093cbac3833d2f8b04413417bb622779669bec5")
  set(_dist_base "https://static.rust-lang.org/dist/${_rust_date}")
  set(_rustc_pkg "rustc-${_rust_version}-${_rust_target}")
  set(_std_pkg "rust-std-${_rust_version}-${_rust_target}")
  set(_cargo_pkg "cargo-${_rust_version}-${_rust_target}")

  set(_deps_root "${CMAKE_CURRENT_SOURCE_DIR}/../build-artifacts/dependencies")
  set(_rust_root "${_deps_root}/rust-${_rust_version}")
  set(_cargo_home "${_deps_root}/cargo-home")
  set(_local_rustc "${_rust_root}/bin/rustc.exe")
  set(_local_cargo "${_rust_root}/bin/cargo.exe")
  set(_rustc "")
  set(_cargo "")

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

  if(LUME_CARGO)
    _lume_cargo_usable("${LUME_CARGO}" _cargo_override_ok)
    if(NOT _cargo_override_ok)
      message(FATAL_ERROR "LUME_CARGO (${LUME_CARGO}) is missing or older than 1.90.0")
    endif()
    set(_cargo "${LUME_CARGO}")
  else()
    get_filename_component(_rustc_dir "${_rustc}" DIRECTORY)
    if(EXISTS "${_rustc_dir}/cargo.exe")
      set(_cargo "${_rustc_dir}/cargo.exe")
    elseif(EXISTS "${_local_cargo}")
      set(_cargo "${_local_cargo}")
    else()
      find_program(_sys_cargo NAMES cargo NO_CACHE)
      if(_sys_cargo)
        _lume_cargo_usable("${_sys_cargo}" _sys_cargo_ok)
        if(_sys_cargo_ok)
          set(_cargo "${_sys_cargo}")
        endif()
      endif()
    endif()
  endif()

  if(NOT _cargo)
    file(MAKE_DIRECTORY "${_rust_root}")
    set(_cargo_tar "${_rust_root}/${_cargo_pkg}.tar.xz")
    _lume_download_rust_archive("${_dist_base}/${_cargo_pkg}.tar.xz" "${_cargo_tar}" "${_cargo_sha256}")

    set(_stage "${_rust_root}/_extract_cargo")
    file(REMOVE_RECURSE "${_stage}")
    file(MAKE_DIRECTORY "${_stage}")
    file(ARCHIVE_EXTRACT INPUT "${_cargo_tar}" DESTINATION "${_stage}")
    file(COPY "${_stage}/${_cargo_pkg}/cargo/bin" DESTINATION "${_rust_root}")
    file(REMOVE_RECURSE "${_stage}")

    if(NOT EXISTS "${_local_cargo}")
      message(FATAL_ERROR "Failed to extract pinned Cargo ${_rust_version} into ${_rust_root}")
    endif()
    set(_cargo "${_local_cargo}")
  endif()

  set(_crate_dir "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/control_center/rust")
  set(_manifest "${_crate_dir}/Cargo.toml")
  set(_vendor_crates "${CMAKE_CURRENT_SOURCE_DIR}/vendor/smooth/crates")
  set(_target_dir "${CMAKE_CURRENT_BINARY_DIR}/smooth-cargo")
  set(_lib "${_target_dir}/${_rust_target}/release/halodesk_smooth.lib")

  if(NOT TARGET lume-quick-panel-rust-build)
    file(GLOB_RECURSE _rust_sources CONFIGURE_DEPENDS
      "${_crate_dir}/*.rs"
      "${_crate_dir}/Cargo.toml"
      "${_crate_dir}/Cargo.lock"
      "${_vendor_crates}/*.rs"
      "${_vendor_crates}/*.toml")
    list(APPEND _rust_sources "${_manifest}")
    list(REMOVE_DUPLICATES _rust_sources)

    add_custom_command(
      OUTPUT "${_lib}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${_cargo_home}"
      COMMAND "${CMAKE_COMMAND}" -E env
        "RUSTC=${_rustc}"
        "CARGO_HOME=${_cargo_home}"
        "RUSTFLAGS=-Ctarget-feature=+crt-static"
        "${_cargo}" build
          --manifest-path "${_manifest}"
          --target-dir "${_target_dir}"
          --target "${_rust_target}"
          --release
          --locked
      COMMAND "${CMAKE_COMMAND}" -E touch_nocreate "${_lib}"
      DEPENDS ${_rust_sources}
      COMMENT "Building halodesk_smooth Rust staticlib"
      VERBATIM)
    add_custom_target(lume-quick-panel-rust-build DEPENDS "${_lib}")
  endif()

  # Both the panel and short-lived Dock menus use this one composition library.
  foreach(_client IN ITEMS "${target}" ${ARGN})
    add_dependencies("${_client}" lume-quick-panel-rust-build)
    target_link_libraries("${_client}" PRIVATE "${_lib}"
      ws2_32 userenv bcrypt ntdll advapi32 synchronization kernel32 windowsapp CoreMessaging)
  endforeach()
endfunction()
