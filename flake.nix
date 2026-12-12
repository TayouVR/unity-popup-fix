{
  description = "Fix Unity editor popup WM_CLASS (LD_PRELOAD shim) + RE shell";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs {
        inherit system;
        config.allowUnfree = true;
      };

      unity-popupfix = pkgs.stdenv.mkDerivation {
        pname = "unity-popupfix";
        version = "0.1.0";
        src = ./.;
        nativeBuildInputs = [ pkgs.pkg-config ];
        buildInputs = [ pkgs.libX11 ];
        buildPhase = ''
          $CC -shared -fPIC -O2 -o unity-popupfix.so unity-popupfix.c \
            $(pkg-config --cflags --libs x11) -ldl
        '';
        installPhase = ''
          mkdir -p $out/lib
          cp unity-popupfix.so $out/lib/
        '';
      };

      # The unityhub FHS environment the editor needs to find its libraries.
      fhsEnv = "${pkgs.unityhub.fhsEnv}/bin/unityhub-fhs-env";

      unityEditor = "$HOME/Unity/Hub/Editor/6000.0.67f1/Editor/Unity";

      # Launch the editor DIRECTLY on a project (skips the Hub UI).
      # Usage:
      #   unity-popupfix /path/to/Project [more Unity args]
      #   unity-popupfix -projectPath /path/to/Project [more Unity args]
      runner = pkgs.writeShellScriptBin "unity-popupfix" ''
        set -e
        SHIM="${unity-popupfix}/lib/unity-popupfix.so"
        EDITOR="''${UNITY_EDITOR:-${unityEditor}}"
        if [ ! -f "$EDITOR" ]; then
          echo "unity-popupfix: editor not found at $EDITOR" >&2
          echo "set UNITY_EDITOR to the Unity binary path" >&2
          exit 1
        fi

        # Convert the first directory argument into -projectPath so the editor
        # opens that project directly instead of the Hub project selector.
        args=("$@")
        has_pp=0
        for a in "''${args[@]}"; do
          case "$a" in -projectPath|-projectPath=*) has_pp=1;; esac
        done
        if [ "$has_pp" -eq 0 ]; then
          for i in "''${!args[@]}"; do
            if [ -d "''${args[$i]:-}" ]; then
              proj="''${args[$i]}"
              unset 'args[$i]'
              args=("-projectPath" "$proj" "''${args[@]}")
              break
            fi
          done
        fi

        export LD_PRELOAD="$SHIM''${LD_PRELOAD:+:$LD_PRELOAD}"
        # config passthrough: UNITY_POPUP_CLASS / UNITY_POPUP_NAME / UNITY_POPUP_TYPES /
        #                     UNITY_POPUP_DEBUG / UNITY_POPUP_LOG
        exec "${fhsEnv}" "$EDITOR" "''${args[@]}"
      '';

    in
    {
      packages.${system} = {
        inherit unity-popupfix;
        default = runner;
        runner = runner;
      };

      apps.${system}.default = {
        type = "app";
        program = "${runner}/bin/unity-popupfix";
      };

      devShells.${system}.default = pkgs.mkShell {
        packages = with pkgs; [
          ghidra-bin
          rizin
          binutils
          gdb
          ltrace
          strace
          patchelf
          python3
          xprop
          xwininfo
          xdpyinfo
          xorg-server
          clang
          gnumake
          pkg-config
          libX11
        ];
      };
    };
}
