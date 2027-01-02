#!/bin/sh
# Stops a private email address, or a file that .gitignore names, from getting onto GitHub.
# As a hook, before each push: cp .github/check-push.sh .git/hooks/pre-push. It looks at every commit that GitHub does not have yet.
# In the build check: sh .github/check-push.sh <commit>. It looks at the whole history, but only at the owner's own address:
# what other people put in their commits is up to them.
owner=mes4ever00
noreply='@users[.]noreply[.]github[.]com$|^noreply@(github|anthropic)[.]com$'
bad=0

check() {           # <commit> <only this name, or empty> <arguments of git log>...
    commit=$1 who=$2; shift 2
    found=$(git log "$@" --format='%h%x09%an%x09%ae%n%h%x09%cn%x09%ce' | awk -F '\t' -v who="$who" -v ok="$noreply" '(who == "" || $2 == who) && $3 !~ ok { print $1 }' | sort -u)
    # The log of the build check is public, so it does not say which commits
    [ -z "$found" ] || { bad=1; echo "Commits with a private email address:" $([ -n "$who" ] && echo "$found" | wc -l || echo "$found"); }
    found=$(git ls-tree -r --name-only "$commit" | git check-ignore --no-index --stdin)
    [ -z "$found" ] || { bad=1; echo "Files that .gitignore names:"; echo "$found"; }
}

if [ "$(basename "$0")" = pre-push ]; then
    while read -r _ commit _ _; do
        case $commit in *[!0]*) check "$commit" '' "$commit" --not --remotes ;; esac        # all 0: a branch is deleted
    done
else
    check "${1:?which commit?}" "$owner" "$1"
fi
[ $bad = 0 ] || { echo 'Stopped. Use the noreply address of GitHub, and take these files out of the commit.'; exit 1; }
