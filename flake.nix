# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
{
  description = "aeolus: portable C++20 event execution engine";

  inputs = {
    nixpkgs.url = "git+https://github.com/NixOS/nixpkgs?ref=nixos-24.05&shallow=1";
    systems.url = "git+https://github.com/nix-systems/default?shallow=1";
    flake-utils = {
      url = "git+https://github.com/numtide/flake-utils?shallow=1";
      inputs.systems.follows = "systems";
    };
  };

  outputs = { self, nixpkgs, flake-utils, ... }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = import nixpkgs { inherit system; };
      in
      {
        devShells = {
          default = pkgs.mkShell {
            name = "aeolus";
            packages = with pkgs; [
              gcc-arm-embedded
              pkgsCross.aarch64-multiplatform.buildPackages.gcc
              qemu
              cmake
              ninja
              clang
              clang-tools
              llvmPackages.libllvm
              gtest
              python3
              python3Packages.pyelftools
              dtc
              git
            ];
            shellHook = ''
              export PS1="[aeolus] \w $ "
            '';
          };

          arm = pkgs.mkShell {
            name = "aeolus-arm";
            packages = [
              pkgs.gcc-arm-embedded
              pkgs.qemu
              pkgs.cmake
              pkgs.ninja
              pkgs.python3
            ];
          };

          aarch64 = pkgs.mkShell {
            name = "aeolus-aarch64";
            packages = [
              pkgs.pkgsCross.aarch64-multiplatform.buildPackages.gcc
              pkgs.qemu
              pkgs.cmake
              pkgs.ninja
              pkgs.python3
            ];
          };
        };
      });
}
