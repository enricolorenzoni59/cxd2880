#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
set -euo pipefail

# mktemp -d makes $work 0700 and mkdir would follow the caller's umask, but
# dpkg-deb refuses a control directory that is not 0755..0775: a CI step that
# raised umask to 077 for a key file used to fail here with
# "control directory has bad permissions 700". Fix the umask for the whole
# build instead of chasing each directory.
umask 022

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
	default_version="1.4.1+rebuild.$(git rev-list --count HEAD).g$(git rev-parse --short=7 HEAD)"
	default_timestamp="$(git show -s --format=%ct HEAD)"
else
	default_version=1.4.1+rebuild.0
	default_timestamp="$(date +%s)"
fi
version="${VERSION:-$default_version}"
if [[ ! $version =~ ^[0-9][a-zA-Z0-9.+~-]*$ ]]; then
	printf 'Invalid package version: %s\n' "$version" >&2
	exit 1
fi
dpkg --validate-version "$version"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$default_timestamp}"

package=cxd2880-kmod-dkms
dist="${DISTDIR:-$root/dist}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
chmod 0755 "$work"

source_dir="$work/usr/src/cxd2880-kmod-$version"
doc_dir="$work/usr/share/doc/$package"
mkdir -p "$source_dir/kmod" "$source_dir/spi" "$doc_dir" "$work/DEBIAN" "$dist"

install -m 0644 Makefile LICENSE README.md "$source_dir/"
install -m 0644 kmod/Makefile kmod/Kconfig "$source_dir/kmod/"
install -m 0644 spi/Makefile "$source_dir/spi/"
for file in kmod/*.[ch] spi/*.[ch]; do
	case "$file" in
	*.mod.c) continue ;;
	esac
	install -m 0644 "$file" "$source_dir/$file"
done

sed "s/@VERSION@/$version/g" packaging/dkms.conf.in > "$source_dir/dkms.conf"
sed "s/@VERSION@/$version/g" packaging/debian/control.in > "$work/DEBIAN/control"
for script in postinst prerm; do
	sed "s/@VERSION@/$version/g" "packaging/debian/$script" > "$work/DEBIAN/$script"
	chmod 0755 "$work/DEBIAN/$script"
done

install -m 0644 README.md "$doc_dir/"
cat > "$doc_dir/copyright" <<'COPYRIGHT'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: cxd2880
Source: https://github.com/enricolorenzoni59/cxd2880

Files: *
Copyright: 2016, 2017, 2018 Sony Semiconductor Solutions Corporation
           2026 Enrico Lorenzoni
License: GPL-2

License: GPL-2
 On Debian systems the complete text of the GNU General Public License
 version 2 is in /usr/share/common-licenses/GPL-2.
COPYRIGHT

changelog=changelog.gz
if [[ $version == *-* ]]; then
	changelog=changelog.Debian.gz
fi
{
	printf '%s (%s) unstable; urgency=medium\n\n' "$package" "$version"
	printf '  * Package source snapshot %s.\n\n' "$version"
	printf ' -- Enrico Lorenzoni <enricolorenzoni59@gmail.com>  %s\n' \
		"$(date -u -R -d "@$SOURCE_DATE_EPOCH")"
} | gzip -9n > "$doc_dir/$changelog"

deb="$dist/${package}_${version}_all.deb"
dpkg-deb --root-owner-group -Zxz --build "$work" "$deb" >/dev/null
printf '%s\n' "$deb"
