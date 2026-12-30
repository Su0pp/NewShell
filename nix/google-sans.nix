# The text font. The google-fonts package has it too, among all the others, which are more than a gigabyte.
{
  lib,
  stdenvNoCC,
  fetchurl,
}:

let
  commit = "5026800714d07231937d92eb4cceabf06e05d74e";
  file =
    name: hash:
    fetchurl {
      name = lib.replaceStrings [ "%5B" "%5D" "," ] [ "-" "" "-" ] name;
      url = "https://raw.githubusercontent.com/google/fonts/${commit}/ofl/googlesans/${name}";
      inherit hash;
    };
in
stdenvNoCC.mkDerivation {
  pname = "google-sans";
  version = "0-unstable-2026-11-26";
  dontUnpack = true;

  installPhase = ''
    runHook preInstall
    install -Dm444 ${file "GoogleSans%5BGRAD,opsz,wght%5D.ttf" "sha256-0Kh9g1qUS4tA0OgqVlG7WauXuTairu1ZRutX57KjqQo="} \
      $out/share/fonts/truetype/GoogleSans.ttf
    install -Dm444 ${file "GoogleSans-Italic%5BGRAD,opsz,wght%5D.ttf" "sha256-tmYqvSExytGySHUBSafytkT4cevMmvf+TNETXNKQttE="} \
      $out/share/fonts/truetype/GoogleSans-Italic.ttf
    install -Dm444 ${file "OFL.txt" "sha256-K3XvIPE9g6dRSu5FLEeCwgzcn/Le4XYA9E03oG1PuVg="} \
      $out/share/licenses/google-sans/OFL.txt
    runHook postInstall
  '';

  meta = {
    description = "Google Sans typeface";
    homepage = "https://fonts.google.com/specimen/Google+Sans";
    license = lib.licenses.ofl;
    platforms = lib.platforms.all;
  };
}
