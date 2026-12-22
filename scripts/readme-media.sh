#!/bin/bash
# Makes the screenshots and the video for README.md in .github/media/ from the user interface itself.
# Usage: DEMO=<folder> scripts/readme-media.sh stills|clips|video [workdir]
#   stills  the screenshots
#   clips   the recordings the video is cut from (rec/*.mp4), and screenA.mp4 / screenB.mp4 for the TV in the room
#   video   cuts demo.mp4 and the moving picture at the top (hero.webp) from the clips and the two rendered shots
# DEMO holds what is not in the repository: mock/ (artwork for the invented films in scripts/mocks/peezy-mock.py),
# electricity-prices.txt (a saved day of prices), rec/ and room/ (shotA.mp4 and shotB.mp4, made with Blender by
# scripts/readme-room.py - see its first lines).
# Needs ffmpeg with libx264/libwebp/drawtext and python3-pillow. Only demo data may end up in the pictures: the films are
# invented, the helpers are stubs (a made-up IP, no network scans, nothing that can restart or change this PC), Plex and
# TeslaMate are the fake servers in scripts/mocks. DRTV, YouTube and the like show other people's pictures: leave them out.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WHAT=$1; W=${2:-/tmp/notatv-readme}
DEMO=${DEMO:-$HOME/notatv-design/demo}
OUT=$ROOT/.github/media; REC=$DEMO/rec; ROOM=$DEMO/room
[ -d "$DEMO/mock" ] || { echo "DEMO=$DEMO has no mock/"; exit 1; }
mkdir -p "$W/helpers" "$OUT" "$REC"
MOCKS=

setup() {
	# helpers: "net ip" answers a made-up address; apppkg is the real one (App Store catalog, read only)
	printf '#!/bin/sh\n[ "$1" = ip ] && echo 192.168.1.20\nexit 0\n' > "$W/helpers/net"
	chmod +x "$W/helpers/net"
	ln -sf "$ROOT/external/board/notatv/rootfs-overlay/usr/libexec/notatv/apppkg" "$W/helpers/apppkg"
	export TVSHELL_HELPERS=$W/helpers TVSHELL_TESLA_NOSCAN=1 TIMEOUT=170
	make -s -C "$ROOT/src/shell" tvshell; make -s -C "$ROOT/src/apps"
	MOCK_ART=$DEMO/mock MOCK_STARTED="1:0.42,3:0.71,2:0.18,7:0.55,s:0.35" python3 "$ROOT/scripts/mocks/peezy-mock.py" >/dev/null 2>&1 & MOCKS=$!
	NCARS=2 python3 "$ROOT/scripts/mocks/teslamate-mock.py" 18830 >/dev/null 2>&1 & MOCKS="$MOCKS $!"
	trap 'kill $MOCKS' EXIT
	sleep 1
}
run() { # name script [record.mp4] [more settings]
	local d=$W/$1
	rm -rf "$d"; mkdir -p "$d/data"
	printf "setup_done=1\nlanguage=en\nupdate_repo=fjallefar/NotaTV\nel_grid=5790000705184\nplex_token=PLEXTOKEN\nplex_client_id=demo\ntesla_host=127.0.0.1\ntesla_port=18830\napp_tesla=1\n$4" > "$d/data/notatv.conf"
	echo '[{"id":"plexmock","name":"Home","uri":"http://127.0.0.1:32499","token":"PLEXTOKEN","owner":"","hidden":"","owned":true,"enabled":true}]' > "$d/data/plex-servers.json"
	cp "$DEMO/electricity-prices.txt" "$d/data/" 2>/dev/null || true
	TVSHELL_RECORD=$3 "$ROOT/scripts/uitest.sh" "$d" "$2" >/dev/null
}
runs_done() { local p; for p in $(jobs -p); do case " $MOCKS " in *" $p "*) ;; *) wait "$p" ;; esac; done; }
keys() { local i; for ((i = 0; i < $2; i++)); do printf 'k:%s;w:%s;' "$1" "$3"; done; } # key times wait

# without recording "w:" counts frames at full speed (hundreds per second), so the waits are long. The apps on the home
# screen: Live TV 0, Channels 1, Plex 2 ... Weather 9, Electricity price 10, Tesla 13. Three runs at a time.
stills() {
	setup
	run home "w:200;$(keys down 2 8)w:400;s:a;q" &
	run grid "w:200;$(keys right 2 8)w:400;s:a;q" "" 'home_view=grid\n' &
	run plex "w:100;o:app:plex;w:700;k:down;w:60;k:down;w:60;$(keys right 3 20)w:300;s:a;q" & runs_done
	run control-center "w:200;$(keys down 2 8)w:300;k:left;w:300;s:a;q" &
	run electricity "w:100;o:app:electricity;w:800;s:a;q" &
	run weather "w:100;o:app:weather;w:1000;s:a;q" & runs_done
	run tesla "w:100;o:app:tesla;w:1000;s:a;q" &
	run settings "w:200;o:settings:3;w:300;k:right;w:30;k:down;w:300;s:a;q" &
	run appstore "w:100;o:appstore;w:3000;$(keys down 2 20)k:right;w:300;s:a;q" & runs_done
	for n in home grid plex control-center electricity weather tesla settings appstore; do
		python3 -c "import sys; from PIL import Image; Image.open(sys.argv[1]).convert('RGB').resize((1600, 900), Image.LANCZOS).save(sys.argv[2], 'WEBP', quality=86, method=6)" \
			"$W/$n/a.png" "$OUT/$n.webp"
	done
}

# recorded at 30 fps, here "w:30" is one second
clips() {
	setup
	# the same time on every clock, so nothing jumps at the cuts (package faketime)
	local L; L=$(ls /usr/lib/*/faketime/libfaketime.so.1 2>/dev/null | head -1)
	export FAKETIME_DONT_FAKE_MONOTONIC=1 FAKETIME="$(($(date -u -d '13:25:05' +%s) - $(date +%s)))" LD_PRELOAD=$L
	run list "w:70;k:down;w:20;k:down;w:80;k:right;w:55;$(keys right 3 60)$(keys left 4 9)w:21;k:ok;w:95;k:down;w:50;k:down;w:40;$(keys right 5 22)k:ok;w:90;q" "$REC/list.mp4" &
	run apps "w:60;$(keys down 9 4)w:110;k:down;w:120;k:down;w:16;k:down;w:16;k:down;w:140;q" "$REC/apps.mp4" &
	run gridclip "w:70;o:settings:0;w:45;k:right;w:50;k:down;w:14;k:left;w:14;$(keys down 3 18)w:30;k:right;w:20;$(keys down 5 14)w:20;k:home;w:60;k:right;w:16;k:right;w:60;k:down;w:22;k:right;w:55;k:right;w:55;k:down;w:22;$(keys left 3 22)w:58;q" "$REC/grid.mp4" & runs_done
	unset LD_PRELOAD
	mkdir -p "$ROOM"
	ffmpeg -loglevel error -y -ss 2 -i "$REC/list.mp4" -t 8 -c:v libx264 -crf 14 -g 1 -pix_fmt yuv420p "$ROOM/screenA.mp4"
	ffmpeg -loglevel error -y -ss 18.5 -i "$REC/grid.mp4" -t 9 -c:v libx264 -crf 14 -g 1 -pix_fmt yuv420p "$ROOM/screenB.mp4"
}

# shot A ends exactly where list.mp4 is after 7.667 s, and shot B begins where grid.mp4 is after 18.5 s: both cuts are invisible
video() {
	local A=$ROOT/src/shell/assets SANS SERIF
	SANS=$A/AlbertSans-SemiBold.ttf; SERIF=$A/SourceSerif4-Medium.ttf
	cap() { # text from to
		echo "drawtext=fontfile=$SANS:text='$1':fontsize=36:fontcolor=0xFDF3EA:x=(w-text_w)/2-60:y=62:shadowcolor=black@.55:shadowx=0:shadowy=2:alpha='clip(min((t-$2)/.4,($3-t)/.4),0,1)'"
	}
	local F="setpts=PTS-STARTPTS,scale=1920:1080,format=yuv420p,fps=30,settb=AVTB"
	ffmpeg -loglevel error -y -i "$ROOM/shotA.mp4" -i "$REC/list.mp4" -i "$REC/apps.mp4" -i "$REC/grid.mp4" -i "$ROOM/shotB.mp4" -filter_complex "
		[0]$F[a];
		[1]trim=7.667:13,$F,$(cap 'Pick up where you left off' .5 4.9)[b];
		[1]trim=17:19.4,$F[c1]; [1]trim=20.4:28.4,$F[c2];
		[2]trim=4.6:7.4,$F[d1]; [2]trim=8.2:11.2,$F[d2]; [2]trim=13.4:16.8,$F[d3];
		[3]trim=2.6:6,$F[e1]; [3]trim=14:18.5,$F[e2];
		[4]$F[f];
		[c1][c2]xfade=duration=0.3:offset=2.1,$(cap 'Your own films on Plex and Jellyfin' .5 9.6)[c];
		[d1][d2]xfade=duration=0.4:offset=2.4[d12]; [d12][d3]xfade=duration=0.4:offset=5,$(cap 'Weather, electricity and the car' .4 8)[d];
		[e1][e2]xfade=duration=0.4:offset=3,$(cap 'As a list or as a grid' 3.3 7.3)[e];
		[a][b]concat=n=2,fps=30,settb=AVTB[ab]; [ab][c]xfade=duration=0.4:offset=10.6[abc]; [abc][d]xfade=duration=0.4:offset=20.3[abcd];
		[e][f]concat=n=2,fps=30,settb=AVTB[ef]; [abcd][ef]xfade=duration=0.4:offset=28.3[v];
		color=black:s=1920x1080:r=30:d=44.3,format=yuva420p,colorchannelmixer=aa=.72,fade=in:st=40.6:d=0.9:alpha=1[k];
		[v]tpad=stop_mode=clone:stop_duration=1.6[v2]; [v2][k]overlay=shortest=1,
		drawtext=fontfile=$SERIF:text='NotaTV':fontsize=150:fontcolor=0xFDF3EA:x=(w-text_w)/2:y=400:alpha='clip((t-41)/.8,0,1)',
		drawtext=fontfile=$SANS:text='An open source TV box for Raspberry Pi 4 and 5':fontsize=42:fontcolor=0xFDF3EA:x=(w-text_w)/2:y=590:alpha='clip((t-41.4)/.8,0,1)',format=yuv420p[o]" \
		-map "[o]" -c:v libx264 -preset medium -crf 14 "$W/full.mp4"
	ffmpeg -loglevel error -y -i "$W/full.mp4" -vf scale=1280:-2:flags=lanczos -c:v libx264 -preset veryslow -crf 25 -pix_fmt yuv420p -movflags +faststart -an "$OUT/demo.mp4"
	ffmpeg -loglevel error -y -t 10 -i "$W/full.mp4" -vf "fps=12,scale=800:-2:flags=lanczos" -c:v libwebp -lossless 0 -q:v 42 -compression_level 6 -loop 0 -an "$OUT/hero.webp"
}
case $WHAT in stills | clips | video) $WHAT ;; *) sed -n 2,14p "$0"; exit 1 ;; esac
ls -la "$OUT"
