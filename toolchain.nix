# SPDX-License-Identifier: MIT
# Cross compiler for the Xtensa core of the QCA9377: nix-build toolchain.nix -o out/toolchain
# GNU binutils and GCC with the little-endian, windowed configuration of the ESP32, cut down to what the ROM's code uses:
# no divider, FPU, MAC16, booleans or atomics, and literals at the fixed base (LITBASE) that all code on this chip shares.
{ pkgs ? import <nixpkgs> { } }:
let
  target = "xtensa-qca-elf";
  overlay = "${fetchTarball {
    url = "https://github.com/espressif/xtensa-overlays/archive/ef3bd5ed567e363e714d32402e73f2be99f03cfe.tar.gz";
    sha256 = "09ks6k0fnc8nyx04nds42h57bp7ckj90r3rfcl8rcx2pvymhrrkp";
  }}/xtensa_esp32";
  configure = ''
    chmod -R u+w .
    for o in MAC16 DIV32 CLAMPS THREADPTR RELEASE_SYNC S32C1I BOOLEANS FP FP_DIV FP_RECIP FP_SQRT FP_RSQRT FP_POSTINC DFP_ACCEL; do
      sed -i -E "s/(define XCHAL_HAVE_$o)[[:space:]].*/\\1 0/" include/xtensa-config.h
    done
    sed -i -E 's/(define XSHAL_USE_ABSOLUTE_LITERALS)[[:space:]].*/\1 1/' include/xtensa-config.h
  '';
  binutils = pkgs.stdenv.mkDerivation {
    pname = "${target}-binutils";
    inherit (pkgs.binutils-unwrapped) version src;
    nativeBuildInputs = with pkgs; [ bison flex texinfo perl ];
    buildInputs = [ pkgs.zlib ];
    prePatch = "cp -r --no-preserve=mode ${overlay}/binutils/* .\n" + configure;
    hardeningDisable = [ "format" ];
    configureFlags = [ "--target=${target}" "--disable-nls" "--disable-werror" "--disable-gdb" "--disable-sim" "--disable-gprofng" "--disable-gold" "--with-system-zlib" "--enable-deterministic-archives" ];
    enableParallelBuilding = true;
  };
in
pkgs.stdenv.mkDerivation {
  pname = "${target}-gcc";
  inherit (pkgs.gcc-unwrapped) version src;
  nativeBuildInputs = with pkgs; [ bison flex texinfo perl binutils ];
  buildInputs = with pkgs; [ gmp mpfr libmpc zlib ];
  propagatedBuildInputs = [ binutils ];
  prePatch = "cp -r --no-preserve=mode ${overlay}/gcc/* .\n" + configure;
  hardeningDisable = [ "format" "pic" ];
  preConfigure = "mkdir ../build; cd ../build; configureScript=$(realpath ../$sourceRoot/configure)";
  configureFlags = [ "--target=${target}" "--enable-languages=c" "--without-headers" "--with-newlib" "--disable-shared" "--disable-threads" "--disable-libssp" "--disable-libgomp" "--disable-libquadmath" "--disable-libatomic" "--disable-libstdcxx" "--disable-multilib" "--disable-nls" "--disable-bootstrap" "--with-as=${binutils}/bin/${target}-as" "--with-ld=${binutils}/bin/${target}-ld" ];
  makeFlags = [ "all-gcc" "all-target-libgcc" ];
  installTargets = [ "install-gcc" "install-target-libgcc" ];
  enableParallelBuilding = true;
  dontStrip = true;
  postInstall = "for i in ${binutils}/bin/*; do ln -s $i $out/bin/; done";
}
