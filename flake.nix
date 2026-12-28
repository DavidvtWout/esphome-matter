# If you found this file and don't know what it is, you can safely ignore it.

{
  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

    pre-commit-hooks.url = "github:cachix/pre-commit-hooks.nix";
    pre-commit-hooks.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs =
    { nixpkgs, pre-commit-hooks, ... }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
        "x86_64-darwin"
        "aarch64-darwin"
      ];
      forEachSystem = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});

      preCommitCheck =
        pkgs:
        pre-commit-hooks.lib.${pkgs.stdenv.hostPlatform.system}.run {
          src = ./.;
          hooks.clang-format = {
            enable = true;
            # By default this hook also runs on JSON, which .clang-format doesn't support.
            types_or = [
              "c"
              "c++"
            ];
          };
          hooks.prettier = {
            enable = true;
            files = "\\.(md|yaml)$";
            excludes = [ "^docs/generated/" ];
            settings = {
              print-width = 120;
              prose-wrap = "always";
            };
          };
          hooks.nixfmt.enable = true;
          hooks.ruff = {
            enable = true;
            args = [
              "--select"
              "I"
            ]; # Sort imports
          };
          hooks.ruff-format.enable = true;
        };
    in
    {
      checks = forEachSystem (pkgs: {
        pre-commit = preCommitCheck pkgs;
      });
      formatter = forEachSystem (pkgs: pkgs.nixfmt);

      # Enter dev shell with `nix develop`
      devShells = forEachSystem (
        pkgs:
        let
          mkEsphomeOverride =
            owner: rev: hash: extraOverrides:
            pkgs.esphome.overridePythonAttrs (
              old:
              {
                version = rev;
                src = pkgs.fetchFromGitHub {
                  inherit owner hash rev;
                  repo = "esphome";
                };
                postPatch = ''
                  sed -i \
                    -e 's/"setuptools==[^"]*"/"setuptools"/' \
                    -e 's/"wheel[^"]*"/"wheel"/' \
                    pyproject.toml
                '';
                doCheck = false;
              }
              // extraOverrides
            );

          esphome-2026_9_0 =
            mkEsphomeOverride "esphome" "2026.9.0" "sha256-480otd11EeHJXT6uhc5pBg5k+bjrrCUxD0+6ggLhqxk="
              { };
          esphome-2026_10_0 =
            mkEsphomeOverride "esphome" "2026.10.0" "sha256-0JCrry+AOLY5dmXJWrE5O7uCCDQk5/nKTKI3c+Hf69I="
              { };
          esphome-2026_11_0 =
            mkEsphomeOverride "esphome" "2026.11.0" "sha256-JY7USkJL/+3yd+EE9atCgldrEFox8EZfDTrpKQ3X19w="
              { };
          esphome-2026_12_0 =
            mkEsphomeOverride "esphome" "2026.12.0" "sha256-ndR8+ZS66vy2PpRgM26qjFcHHZvsyGFD0hp6p8qFqpw="
              { };
          esphome-2026_12_2 =
            mkEsphomeOverride "esphome" "2026.12.2" "sha256-TqDIf6k67a+pLG49af43Vsdskszh88I0m9yTcVBQYTs="
              { };

          #  my-esphome =
          #    mkEsphomeOverride "DavidvtWout" "openthread-logging"
          #      "sha256-/sXrTLZidx+pEi0U47dPwReHqZjb/nDviAThLQCo0HY="
          #      {
          #        version = "2026.9.0-dev";
          #        patches = [ ];
          #      };

          mkEsphomeCommand =
            version: package:
            pkgs.writeShellScriptBin "esphome-${version}" ''
              exec ${package}/bin/esphome "$@"
            '';
        in
        {
          default = pkgs.mkShell {
            packages = with pkgs; [
              # Latest esphome is the default:
              esphome-2026_12_2
              # The rest is available as esphome-2026.x.x:
              # Keep these roughly in sync with the validate CI job.
              (mkEsphomeCommand "2026.9.0" esphome-2026_9_0)
              (mkEsphomeCommand "2026.10.0" esphome-2026_10_0)
              (mkEsphomeCommand "2026.11.0" esphome-2026_11_0)
              (mkEsphomeCommand "2026.12.0" esphome-2026_12_0)
              (mkEsphomeCommand "2026.12.2" esphome-2026_12_2)
              # (mkEsphomeCommand "fork" my-esphome)
              clang-tools
              esptool
              ruff
              # Picked up automatically by ESPHome's native ESP-IDF toolchain
              ccache
            ];
            shellHook = ''
              ${(preCommitCheck pkgs).shellHook}
              esphome version
            '';
          };
        }
      );
    };
}
