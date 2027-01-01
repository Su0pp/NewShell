{
  lib,
  stdenv,
  runCommand,
  meson,
  ninja,
  pkg-config,
  wayland-scanner,
  cairo,
  curl,
  gdk-pixbuf,
  glib,
  libdrm,
  libgbm,
  libGL,
  libpulseaudio,
  librsvg,
  libxkbcommon,
  nlohmann_json,
  pam,
  pango,
  systemdLibs,
  wayland,
  wayland-protocols,
  webp-pixbuf-loader,
}:

let
  # gdk-pixbuf reads SVG and WebP through these, and only finds loaders it is told about.
  webp = runCommand "webp-pixbuf-loaders" { } ''
    mkdir $out
    ln -s ${webp-pixbuf-loader}/${gdk-pixbuf.binaryDir}/webp-loaders.cache $out/loaders.cache
  '';
  loaders = [
    "${librsvg.out}/${gdk-pixbuf.binaryDir}"
    "${webp}"
  ];
in
stdenv.mkDerivation {
  pname = "newshell";
  # The version is in one place only.
  version = builtins.head (builtins.match ".*version: '([0-9.]+)',\n  license:.*" (builtins.readFile ../meson.build));

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../LICENSE
      ../meson.build
      ../meson_options.txt
      ../protocols
      ../src
      ../tests
    ];
  };

  strictDeps = true;
  nativeBuildInputs = [
    meson
    ninja
    pkg-config
    wayland-scanner
  ];
  buildInputs = [
    cairo
    curl
    gdk-pixbuf
    glib
    libdrm
    libgbm
    libGL
    libpulseaudio
    libxkbcommon
    nlohmann_json
    pam
    pango
    systemdLibs
    wayland
    wayland-protocols
  ];

  mesonBuildType = "release";
  mesonFlags = [ (lib.mesonOption "pixbuf_loaders" (lib.concatStringsSep ":" loaders)) ];

  # Not wrapped in a script: `NewShell toggle …` finds the running shell by the name of its program.
  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck
    $out/bin/NewShell help > /dev/null
    test -L $out/bin/newshell-share-picker
    runHook postInstallCheck
  '';

  meta = {
    description = "Wayland desktop shell for Hyprland and niri";
    homepage = "https://github.com/Su0pp/NewShell";
    license = lib.licenses.gpl3Plus;
    platforms = lib.platforms.linux;
    mainProgram = "NewShell";
  };
}
