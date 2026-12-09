#!/bin/sh
# Before and after of analysis_bench: the same bench at another commit and at this checkout.
#
#   bench/ab.sh build BEFORE_DIR              Release builds in build-ab/before and build-ab/after
#   bench/ab.sh digest CORPUS N FIELD         both builds' term digests; fails unless equal
#   bench/ab.sh tokenize CORPUS N ROUNDS MAX  tokenize runs interleaved (before, after) ROUNDS times;
#                                             fails unless Xapiand's configuration's median
#                                             after/before CPU per document is at most MAX
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
out=$here/build-ab
case $1 in
build)
	for side in before after; do
		src=$here
		[ $side = before ] && src=$2
		cmake -S "$src" -B "$out/$side" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
		cmake --build "$out/$side" --target analysis_bench >/dev/null
	done
	echo "built: before $(git -C "$2" rev-parse --short HEAD), after $(git -C "$here" rev-parse --short HEAD)"
	;;
digest)
	for side in before after; do "$out/$side/analysis_bench" "$2" "$3" digest "$4" >"$out/digest.$side"; done
	paste -d'|' "$out/digest.before" "$out/digest.after"
	cmp -s "$out/digest.before" "$out/digest.after" && echo "digests: equal" || { echo "digests: DIFFER"; exit 1; }
	;;
tokenize)
	: >"$out/tokenize.log"
	i=0
	while [ $i -lt "$4" ]; do
		for side in before after; do "$out/$side/analysis_bench" "$2" "$3" tokenize | sed "s/^/$side /" >>"$out/tokenize.log"; done
		i=$((i + 1))
	done
	cat "$out/tokenize.log"
	# Median ns/doc per side and configuration, and their ratio.
	awk -v max="$5" '
		{ for (f = 1; f <= NF; ++f) if ($f == "ns/doc") v[$1 " " $3] = v[$1 " " $3] " " $(f - 1) }
		function median(s,   a, n, i, j, t) {
			n = split(s, a, " ")
			for (i = 1; i <= n; ++i) for (j = i + 1; j <= n; ++j) if (a[j] + 0 < a[i] + 0) { t = a[i]; a[i] = a[j]; a[j] = t }
			return n % 2 ? a[(n + 1) / 2] : (a[n / 2] + a[n / 2 + 1]) / 2
		}
		END {
			bad = 0
			for (k in v) {
				split(k, kk, " ")
				if (kk[1] != "before") continue
				b = median(v[k]); a = median(v["after " kk[2]])
				printf "median %s before %.1f ns/doc, after %.1f ns/doc, after/before %.3f (%.2fx faster)\n", kk[2], b, a, a / b, b / a
				if (kk[2] == "xapiand:" && a / b > max) bad = 1
			}
			exit bad
		}' "$out/tokenize.log"
	;;
*)
	echo "usage: bench/ab.sh build BEFORE_DIR | digest CORPUS N FIELD | tokenize CORPUS N ROUNDS MAX" >&2
	exit 2
	;;
esac
