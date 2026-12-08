{
  stdenv,
  fetchurl,
  unzip,
  cmake,
  arrow-cpp,
}:
stdenv.mkDerivation {
  pname = "rerun-sdk";
  version = "0.45.0";
  src = fetchurl {
    url = "https://github.com/rerun-io/rerun/releases/download/0.45.0/rerun_cpp_sdk.zip";
    sha256 = "0g4p0ky8y7mrdnk5xqal6wq7p8ysgpbrjy8m6vzjkzah92vbsvp6";
  };
  nativeBuildInputs = [
    unzip
    cmake
  ];
  # librerun_sdk is a static library, so its users must link Arrow too.
  propagatedBuildInputs = [ arrow-cpp ];
  cmakeFlags = [ "-DRERUN_DOWNLOAD_AND_BUILD_ARROW=OFF" ];
}
