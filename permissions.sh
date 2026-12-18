#!/bin/zsh -f
# Run as the logged-in user. Only the two literal pmset arguments are authorized.
set -eu
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
[[ "$(uname)" == Darwin && "$EUID" -ne 0 && "$EUID" == "$UID" ]] || {
    print -u2 "请在 Mac 上以自己的账户运行此脚本，不要在前面加 sudo。"
    exit 1
}
target="/private/etc/sudoers.d/dimlid-$UID"
rule="#$UID ALL=(root) NOPASSWD: /usr/bin/pmset -a disablesleep 1, /usr/bin/pmset -a disablesleep 0"
print -r -- "$target"
print -r -- "$rule"
case "${1:-show}" in
    show) exit 0 ;;
    install) print '允许此账户下的任何程序免密执行上面两条命令。权限会保留到手动撤销。' ;;
    remove) print '请先开盖，关闭防休眠并退出息幕。将只撤销上面列出的授权。' ;;
    *) print -u2 '用法: zsh -f permissions.sh [show|install|remove]'; exit 2 ;;
esac
read -r "choice?确认 $1 请输入 $1 并回车，其他输入取消: "
[[ "$choice" == "$1" ]] || exit 1

# Generate and validate the rule inside a root-owned directory before linking it.
# Never overwrite an existing policy or remove a file with different contents.
sudo /bin/sh -eu -c '
    PATH=/usr/bin:/bin:/usr/sbin:/sbin
    case "$SUDO_UID" in ""|0|*[!0-9]*) exit 1;; esac
    cd /private/etc/sudoers.d
    file="dimlid-$SUDO_UID"
    tmp=$(mktemp .dimlid.XXXXXXXX)
    trap '\''rm -f "$tmp"'\'' EXIT
    printf "#%s ALL=(root) NOPASSWD: /usr/bin/pmset -a disablesleep 1, /usr/bin/pmset -a disablesleep 0\n" "$SUDO_UID" > "$tmp"
    chmod 0440 "$tmp"
    visudo -cf "$tmp"
    if [ -L "$file" ]; then exit 1; fi
    if [ -e "$file" ]; then
        cmp -s "$file" "$tmp" || { echo "已有不同配置，请管理员检查。" >&2; exit 1; }
        if [ "$1" = remove ]; then rm "$file"; fi
    elif [ "$1" = install ]; then
        ln "$tmp" "$file"
        visudo -c >/dev/null || { rm "$file"; exit 1; }
    fi
' dimlid "$1"
print "已完成 $1。"
