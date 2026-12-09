{
  stdenv,
  cmake,
  ninja,
  arrow-cpp,
  rerun,
  zstd,
}:
stdenv.mkDerivation {
  pname = "rerun-sdk";
  inherit (rerun) version;

  # Reassemble the CMake source layout from nixpkgs' rerun.dev (which ships
  # the C++ sources and unconfigured CMake files, but does not compile librerun_sdk).
  unpackPhase = ''
    runHook preUnpack
    cp -r ${rerun.dev}/lib/cmake/rerun_sdk/. .
    cp -r ${rerun.dev}/include src
    chmod -R u+w .
    runHook postUnpack
  '';

  nativeBuildInputs = [
    cmake
    ninja
  ];

  # librerun_sdk is a static library, so its users must link Arrow and zstd too.
  propagatedBuildInputs = [
    arrow-cpp
    zstd
  ];

  cmakeFlags = [
    "-DRERUN_DOWNLOAD_AND_BUILD_ARROW=OFF"
    "-DRERUN_C_LIB=${rerun.out}/lib/librerun_c.a"
  ];

  # nixpkgs builds librerun_c.a with ZSTD_SYS_USE_PKG_CONFIG=1 (dynamically against
  # system zstd rather than vendoring it), so expose zstd on the rerun_c target.
  postInstall = ''
    cat >> "$out/lib/cmake/rerun_sdk/rerun_sdkConfig.cmake" <<'EOF'

    include(CMakeFindDependencyMacro)
    find_dependency(zstd)
    target_link_libraries(rerun_c INTERFACE zstd::libzstd)
    EOF
  '';
}
