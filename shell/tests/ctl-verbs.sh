#!/bin/sh
# every verb ctl_run answers has its line in ctl-verbs.h (what carbonian-ctl describe and carbonian-mcp give), and no other
src=${SRC_DIR:-$(dirname "$0")/..}/src
code=$( { grep -o 'strcmp(verb, "[a-z]*")' "$src/ctl.c" | sed 's/.*"\(.*\)")/\1/'
	grep -q 'strcmp(c->buf, "watch")' "$src/ctl.c" && echo watch
	grep -q 'strncmp(line, "toast' "$src/ctl.c" && echo toast
	grep -q 'strcmp(arg, "home")' "$src/ctl.c" && echo 'vr home'; } | sort -u)
table=$(grep -o '^	{"[a-z ]*"' "$src/ctl-verbs.h" | sed 's/^	{"//; s/"$//' | sort -u)
[ "$code" = "$table" ] && { echo "ctl-verbs: $(echo "$table" | wc -l) verbs"; exit 0; }
echo "ctl-verbs.h and ctl.c differ (< ctl.c, > ctl-verbs.h):"
t=$(mktemp); echo "$code" > "$t"; echo "$table" | diff "$t" -; rm -f "$t"
exit 1
