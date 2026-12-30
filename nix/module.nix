{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.programs.newshell;
  login = cfg.greeter;
  hyprland = config.programs.hyprland.enable;
  niri = config.programs.niri.enable;
  xkb = config.services.xserver.xkb;
  home = "/var/lib/newshell-greeter";
  inherit (lib)
    mkDefault
    mkEnableOption
    mkIf
    mkOption
    optionals
    types
    ;

  # The compositor of the login screen: the same as `NewShell greeter setup` writes elsewhere.
  start = quit: "NewShell greeter 2>${home}/state/log; ${quit}";
  hyprlandConfig = ''
    hl.monitor({ output = "", mode = "preferred", position = "auto", scale = "auto" })
    hl.config({
        input = {
            kb_model = "${xkb.model}",
            kb_layout = "${xkb.layout}",
            kb_variant = "${xkb.variant}",
            kb_options = "${xkb.options}",
        },
        misc = {
            disable_hyprland_logo = true,
            disable_splash_rendering = true,
            disable_watchdog_warning = true,
            disable_autoreload = true,
        },
        ecosystem = {
            no_update_news = true,
            no_donation_nag = true,
        },
        animations = {
            enabled = false,
        },
        xwayland = {
            enabled = false,
        },
    })
    hl.on("hyprland.start", function ()
        hl.exec_cmd([[${start ''hyprctl dispatch "hl.dsp.exit()"''}]])
    end)
  '';
  niriConfig = ''
    input {
        keyboard {
            xkb {
                model "${xkb.model}"
                layout "${xkb.layout}"
                variant "${xkb.variant}"
                options "${xkb.options}"
            }
        }
    }
    hotkey-overlay {
        skip-at-startup
    }
    animations {
        off
    }
    spawn-at-startup "sh" "-c" "${start "niri msg action quit --skip-confirmation"}"
    binds {
    }
  '';
  onNiri = login.compositor == "niri";
  compositorConfig =
    if login.configFile != null then
      # Copied into the store: greetd's user cannot read a home folder.
      "${login.configFile}"
    else if onNiri then
      "${pkgs.writeText "newshell-greeter.kdl" niriConfig}"
    else
      "${pkgs.writeText "newshell-greeter.lua" hyprlandConfig}";
  greeter = pkgs.writeShellScript "newshell-greeter" ''
    export HOME=${home}/state
    export PATH=${
      lib.makeBinPath [
        cfg.package
        (if onNiri then config.programs.niri.package else config.programs.hyprland.package)
      ]
    }:/run/wrappers/bin:/run/current-system/sw/bin
    export NEWSHELL_SESSION_DIRS=${config.services.displayManager.sessionData.desktops}/share/wayland-sessions
    ${lib.toShellVars login.environment}
    ${lib.optionalString (login.environment != { }) "export ${toString (lib.attrNames login.environment)}"}
    exec ${if onNiri then "niri -c" else "Hyprland --config"} ${compositorConfig}
  '';
in
{
  options.programs.newshell = {
    enable = mkEnableOption "NewShell, a desktop shell for Hyprland and niri";

    package = mkOption {
      type = types.package;
      default = pkgs.callPackage ./package.nix { };
      defaultText = lib.literalMD "the NewShell this module came with";
      description = "The NewShell to use.";
    };

    everything = mkOption {
      type = types.bool;
      default = true;
      description = ''
        Whether to install the programs and switch on the services that NewShell's features use. Without it only the shell,
        its fonts and what the lock screen and password prompts need are set up. Each service can also be switched off by
        its own option.
      '';
    };

    ocrLanguages = mkOption {
      type = types.listOf types.str;
      default = [ "eng" ];
      example = [
        "eng"
        "fin"
      ];
      description = "The languages that text in screenshots can be read in, by tesseract's names for them.";
    };

    greeter = {
      enable = mkEnableOption "NewShell's login screen, through greetd";

      user = mkOption {
        type = types.str;
        example = "alice";
        description = "Whose wallpaper and colours the login screen has. Everybody can log in.";
      };

      compositor = mkOption {
        type = types.enum [
          "hyprland"
          "niri"
        ];
        default = if hyprland then "hyprland" else "niri";
        defaultText = lib.literalMD "`hyprland` when it is enabled, else `niri`";
        description = "What the login screen runs on.";
      };

      configFile = mkOption {
        type = types.nullOr types.path;
        default = null;
        example = lib.literalExpression "./greeter.lua";
        description = ''
          The compositor's config for the login screen, as `NewShell greeter config` prints it in a session. Without one,
          the monitors get their preferred modes and the keyboard is that of `services.xserver.xkb`.
        '';
      };

      environment = mkOption {
        type = types.attrsOf types.str;
        default = { };
        example = {
          AQ_DRM_DEVICES = "/dev/dri/card1";
        };
        description = "Environment variables for the login screen's compositor, such as which graphics card to use.";
      };
    };
  };

  config = mkIf cfg.enable (
    lib.mkMerge [
      {
        environment.systemPackages = [ cfg.package ];
        fonts.packages = [
          (pkgs.callPackage ./google-sans.nix { })
          pkgs.nerd-fonts.jetbrains-mono
          pkgs.noto-fonts-color-emoji
        ];
        # The lock screen checks the password with this.
        security.pam.services.newshell = { };
        security.polkit.enable = mkDefault true;
      }

      (mkIf cfg.everything {
        environment.systemPackages =
          (with pkgs; [
            awww
            brightnessctl
            cava
            ddcutil
            ffmpeg
            mpvpaper
            sshfs
            (tesseract.override { enableLanguages = cfg.ocrLanguages; })
            wl-clipboard
            wtype
            xdg-utils
          ])
          ++ optionals hyprland [
            pkgs.hyprpaper
            pkgs.hyprsunset
          ]
          ++ optionals niri [
            pkgs.gammastep
            pkgs.swaybg
          ];
        environment.wordlist.enable = mkDefault true;
        hardware.bluetooth.enable = mkDefault true;
        hardware.i2c.enable = mkDefault true; # the brightness of monitors
        programs.gpu-screen-recorder.enable = mkDefault true;
        programs.kdeconnect.enable = mkDefault true; # opens the ports it needs
        services.power-profiles-daemon.enable = mkDefault (!config.services.tlp.enable);
        services.udisks2.enable = mkDefault true;
        # The dialog for choosing files.
        xdg.portal.extraPortals = [ pkgs.xdg-desktop-portal-gtk ];
      })

      (mkIf login.enable {
        assertions = [
          {
            assertion = if onNiri then niri else hyprland;
            message = "programs.newshell.greeter runs on ${login.compositor}: enable programs.${login.compositor} too.";
          }
          {
            assertion = config.users.users ? ${login.user};
            message = "programs.newshell.greeter.user: there is no user called ${login.user}.";
          }
        ];
        services.greetd = {
          enable = true;
          settings.default_session.command = "${greeter}";
        };
        systemd.tmpfiles.settings."10-newshell-greeter" = {
          ${home}.d = {
            mode = "0755";
            user = "root";
            group = "root";
          };
          # The shell of this user puts its wallpaper and colours here.
          "${home}/look".d = {
            mode = "0755";
            user = login.user;
            group = config.users.users.${login.user}.group;
          };
          # Who logged in last, and the log.
          "${home}/state".d = {
            mode = "0700";
            user = config.services.greetd.settings.default_session.user;
            group = "greeter";
          };
        };
      })
    ]
  );
}
