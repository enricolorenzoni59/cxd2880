#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Run in a disposable ARM64 Bookworm container with the Raspberry Pi kernel
# image and matching headers installed.
set -euo pipefail

export KERNEL_VERSION="${1:?usage: test_dkms_lifecycle.sh <kernel-release>}"
package=cxd2880-kmod-dkms
dkms_name=cxd2880-kmod
module_dir="/lib/modules/$KERNEL_VERSION"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# The container shares the host's running kernel. Point dpkg's postinst at
# the Raspberry Pi kernel whose headers and modules were installed for CI.
mkdir "$work/bin"
cat > "$work/bin/uname" <<'UNAME'
#!/bin/sh
if [ "$#" -eq 1 ] && [ "$1" = -r ]; then
	printf '%s\n' "$KERNEL_VERSION"
else
	exec /usr/bin/uname "$@"
fi
UNAME
chmod +x "$work/bin/uname"
export PATH="$work/bin:$PATH"

# Build two packages from this checkout so the test covers both maintainer
# scripts at both versions and works even before the first release.
baseline="$(VERSION=1.4.1+rebuild.0 DISTDIR="$work" packaging/build-deb.sh)"
candidate="$(DISTDIR="$work" packaging/build-deb.sh)"
old="$(dpkg-deb -f "$baseline" Version)"
new="$(dpkg-deb -f "$candidate" Version)"
dpkg --compare-versions "$old" lt "$new"

frontend_stock="$(modinfo -k "$KERNEL_VERSION" -n cxd2880)"
adapter_stock="$(modinfo -k "$KERNEL_VERSION" -n cxd2880-spi)"
case "$frontend_stock:$adapter_stock" in
	"$module_dir"/kernel/*:"$module_dir"/kernel/*) ;;
	*) printf 'Expected stock kernel modules, got %s and %s\n' "$frontend_stock" "$adapter_stock" >&2; exit 1 ;;
esac

assert_installed() {
	local version="$1" module path status expected
	expected="$dkms_name/$version, $KERNEL_VERSION, $(uname -m): installed"

	test "$(dpkg-query -W -f='${Status} ${Version}' "$package")" = "install ok installed $version"
	status="$(dkms status -m "$dkms_name" -k "$KERNEL_VERSION")"
	printf '%s\n' "$status"
	# Bookworm can append "(Original modules exist)" to the status.
	case "$status" in
		"$expected"|"$expected (Original modules exist)") ;;
		*) printf 'Expected one installed DKMS version: %s\n' "$expected" >&2; return 1 ;;
	esac

	for module in cxd2880 cxd2880-spi; do
		path="$(modinfo -k "$KERNEL_VERSION" -n "$module")"
		case "$path" in
			"$module_dir/updates/dkms/$module.ko"|"$module_dir/updates/dkms/$module.ko."*) ;;
			*) printf '%s is resolved from %s, expected updates/dkms\n' "$module" "$path" >&2; return 1 ;;
		esac
		test "$(modinfo -F version "$path")" = "$version"
		test "$(modinfo -F cxd2880_kmod_git "$path")" = "$version"
	done
}

printf 'Install baseline %s over stock modules\n' "$old"
dpkg -i "$baseline"
assert_installed "$old"

printf 'Upgrade from %s to %s\n' "$old" "$new"
dpkg -i "$candidate"
assert_installed "$new"

printf 'Autoinstall %s for %s\n' "$new" "$KERNEL_VERSION"
dkms uninstall -m "$dkms_name" -v "$new" --all
dkms autoinstall -k "$KERNEL_VERSION"
assert_installed "$new"

printf 'Downgrade from %s to %s\n' "$new" "$old"
(
	# DKMS 3.0 compares the first matching file on disk. Temporarily hide
	# the stock copies so it must compare the two packaged module versions.
	mkdir "$work/stock"
	trap 'cp -a "$work/stock/." "$module_dir/kernel/"; depmod -a "$KERNEL_VERSION"' EXIT
	while IFS= read -r -d '' path; do
		saved="$work/stock/${path#"$module_dir/kernel/"}"
		mkdir -p "${saved%/*}"
		mv "$path" "$saved"
	done < <(find "$module_dir/kernel" -type f \
		\( -name 'cxd2880.ko*' -o -name 'cxd2880-spi.ko*' \) -print0)

	dpkg -i "$baseline" 2>&1 | tee "$work/downgrade.log"
	grep -Fx 'cxd2880-kmod-dkms: retrying the CXD2880 module conflict with --force' \
		"$work/downgrade.log"
)
assert_installed "$old"

printf 'Remove %s and verify the stock modules are restored\n' "$old"
dpkg -r "$package"
test -z "$(dkms status -m "$dkms_name")"
test ! -e "/usr/src/$dkms_name-$old"
test ! -e "/usr/src/$dkms_name-$new"
test "$(modinfo -k "$KERNEL_VERSION" -n cxd2880)" = "$frontend_stock"
test "$(modinfo -k "$KERNEL_VERSION" -n cxd2880-spi)" = "$adapter_stock"

printf 'DKMS package lifecycle passed for %s\n' "$KERNEL_VERSION"
