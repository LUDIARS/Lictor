#!/bin/sh
# lictor-link と、別の利用者のプログラムを使う試験 (link_accounts_test.cpp)。root で動かす。
# 利用者は作らない。だれも使っていない番号 (61001 〜 61003) で動かし、一時のフォルダは終わりに消す。
#   sudo sh cpp/tests/link-accounts.sh <build フォルダ>
set -eu
build=$1
work=$(mktemp -d /tmp/lictor-link-test.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
chmod 755 "$work"
mkdir -m 755 "$work/bin" "$work/data"
cp "$build/lictor-link" "$build/lictor_link_accounts_test" "$work/bin/"
# ほかの利用者は build フォルダへ入れないことがあるので、共有ライブラリも並べる。
ldd "$build/lictor-link" "$build/lictor_link_accounts_test" | awk '$3 ~ /^\// && $3 !~ /^\/(usr|lib)/ { print $3 }' | sort -u | while read -r library; do
    cp "$library" "$work/bin/"
done
chmod 755 "$work"/bin/*
LD_LIBRARY_PATH="$work/bin" "$work/bin/lictor_link_accounts_test" "$work/bin/lictor-link" "$work/bin/lictor_link_accounts_test" "$work/data"
