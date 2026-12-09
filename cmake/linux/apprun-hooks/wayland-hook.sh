#!/bin/sh

# Prefer native Wayland with XCB fallback when Wayland QPA plugin is bundled
if [ -n "$QT_QPA_PLATFORM" ]; then
	echo "[${0##*/}] QT_QPA_PLATFORM=\"$QT_QPA_PLATFORM\" was provided, using." >&2
elif [ -e "$APPDIR/usr/plugins/platforms/libqwayland-generic.so" ]; then
	export QT_QPA_PLATFORM="wayland;xcb"
	echo "[${0##*/}] Using QT_QPA_PLATFORM=\"$QT_QPA_PLATFORM\" (Wayland with XCB fallback)." >&2
else
	export QT_QPA_PLATFORM="xcb"
	echo "[${0##*/}] Defaulting to QT_QPA_PLATFORM=\"$QT_QPA_PLATFORM\" for compatibility purposes." >&2
	echo "[${0##*/}] To force wayland, set QT_QPA_PLATFORM=\"wayland\" or call using \"-platform wayland\"." >&2
fi
