#!/bin/sh
# Desktop screenshots of the real app (needs a desktop build: see CMakeLists.txt).
#   tools/shoot.sh <build dir> <out dir>
set -e
BIN="$1/vitanuvio"; OUT="$2"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ASSETS="$(cd "$ROOT/deps/astro" && pwd)"
RUN="$OUT/run"; rm -rf "$RUN"; mkdir -p "$RUN/vn-data"
# Cinemeta for catalogs, two local fixture stream add-ons, OpenSubtitles for subtitles
python3 "$ROOT/tools/fake_addon.py" 8765 & FAKE=$!
trap 'kill $FAKE 2>/dev/null' EXIT
printf '%s\n' https://v3-cinemeta.strem.io/manifest.json http://127.0.0.1:8765/alpha/manifest.json \
  http://127.0.0.1:8765/beta/manifest.json https://opensubtitles-v3.strem.io/manifest.json > "$RUN/vn-data/addons.txt"
shot() {   # name, env...
  name="$1"; shift
  ( cd "$RUN" && env ASTRO_SHOT=1 ASTRO_ASSETS="$ASSETS" "$@" perl -e 'alarm 90; exec @ARGV' "$BIN" ) | sed "s/^/[$name] /"
}
# home, then save four titles to My List, then open the focused movie
shot home VN_SHOTS="700:../01_home.png 1100:../02_details_movie.png" \
  VN_KEYS="702:square 704:right 706:square 708:right 710:square 712:right 714:square 716:left 718:left 720:left 800:confirm"
# a series: details, then the episode shelf
shot series VN_SHOTS="900:../03_home_series_row.png 1250:../04_details_series.png 1400:../05_details_episodes.png 1600:../06_streams.png" \
  VN_KEYS="700:down 760:down 830:right 900:confirm 1260:down 1290:right 1300:right 1450:confirm"
shot search VN_TAB=1 VN_TEXT="star wars" VN_SHOTS="60:../07_search_empty.png 700:../08_search_results.png" VN_KEYS="100:confirm 400:down"
shot mylist VN_TAB=2 VN_SHOTS="400:../09_my_list.png" VN_KEYS="100:right"
shot addons VN_TAB=3 VN_SHOTS="300:../10_addons.png 400:../11_addon_options.png" VN_KEYS="320:down 330:confirm"
shot account VN_TAB=4 VN_SHOTS="200:../12_account.png"
shot player VN_DEMO_PLAYER=1 VN_PLAYER_AT=1500 VN_PLAYER_PAUSED=1 \
  VN_SHOTS="200:../13_player.png 300:../14_player_boost.png 600:../15_player_subtitles.png 900:../16_player_with_subs.png 1100:../17_player_episodes.png 1200:../18_player_audio.png 1300:../19_player_source.png 1400:../20_player_aspect.png 1500:../21_player_fill.png" \
  VN_KEYS="220:triangle 230:right 231:right 232:right 233:right 234:right 310:back 330:down 340:confirm 610:down 620:down 630:confirm 910:left 930:confirm 1110:back 1120:right 1125:right 1140:confirm 1210:back 1220:right 1230:confirm 1310:back 1320:right 1330:confirm 1410:down 1420:confirm"
