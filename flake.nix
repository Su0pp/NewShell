{
  description = "NewShell, a Wayland desktop shell for Hyprland and niri";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      inherit (nixpkgs) lib;
      forAll = f: lib.genAttrs [ "x86_64-linux" "aarch64-linux" ] (system: f nixpkgs.legacyPackages.${system});

      # A system with every part of the module in use, to check that it still fits nixpkgs.
      example =
        compositor: pkgs:
        (lib.nixosSystem {
          modules = [
            self.nixosModules.default
            {
              nixpkgs.pkgs = pkgs;
              boot.loader.grub.enable = false;
              fileSystems."/".device = "none";
              fileSystems."/".fsType = "tmpfs";
              system.stateVersion = lib.trivial.release;
              users.users.alice.isNormalUser = true;
              programs.${compositor}.enable = true;
              programs.newshell = {
                enable = true;
                greeter.enable = true;
                greeter.user = "alice";
              };
            }
          ];
        }).config;
    in
    {
      packages = forAll (pkgs: rec {
        newshell = pkgs.callPackage ./nix/package.nix { };
        google-sans = pkgs.callPackage ./nix/google-sans.nix { };
        default = newshell;
      });

      nixosModules.newshell = ./nix/module.nix;
      nixosModules.default = self.nixosModules.newshell;

      devShells = forAll (pkgs: {
        default = pkgs.mkShell { inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.newshell ]; };
      });

      # The names of everything the module sets up, worked out but not built: that would be a whole system.
      checks = forAll (
        pkgs:
        {
          inherit (self.packages.${pkgs.stdenv.hostPlatform.system}) newshell google-sans;
        }
        // lib.genAttrs [ "hyprland" "niri" ] (
          compositor:
          pkgs.writeText "newshell-on-${compositor}" (
            builtins.unsafeDiscardStringContext (example compositor pkgs).system.build.toplevel.drvPath
          )
        )
      );

      formatter = forAll (pkgs: pkgs.nixfmt);
    };
}
