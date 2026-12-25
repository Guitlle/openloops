/*
 * StudioTheme.h - Central OpenLoops Studio design tokens & zero-churn QSS helpers
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * Centralizes OpenLoops' dark studio color palette, typography/radii tokens,
 * reusable QSS builders, and property-cached style updates (`setStyleSheetIfChanged`)
 * so 30 Hz telemetry loops never re-parse unchanged stylesheets.
 */

#ifndef OPENLOOPS_STUDIO_THEME_H
#define OPENLOOPS_STUDIO_THEME_H

#include <QColor>
#include <QLatin1String>
#include <QString>
#include <QVariant>
#include <QWidget>

namespace lmms::gui::StudioTheme
{

// --- Surface & Border Hex Tokens ---
inline constexpr QLatin1String kBgDeep{"#0B101B"};
inline constexpr QLatin1String kBgPanel{"#101622"};
inline constexpr QLatin1String kBgInput{"#111827"};
inline constexpr QLatin1String kBgCard{"#181E2B"};
inline constexpr QLatin1String kBgElevated{"#202630"};

inline constexpr QLatin1String kBorderSubtle{"#223044"};
inline constexpr QLatin1String kBorderDefault{"#334155"};
inline constexpr QLatin1String kBorderMuted{"#475569"};

// --- Typography Hex Tokens ---
inline constexpr QLatin1String kTextPrimary{"#F1F5F9"};
inline constexpr QLatin1String kTextSecondary{"#CBD5E1"};
inline constexpr QLatin1String kTextMuted{"#94A3B8"};
inline constexpr QLatin1String kTextDim{"#64748B"};

// --- Semantic Accent Hex Tokens ---
inline constexpr QLatin1String kAccentSky{"#38BDF8"};
inline constexpr QLatin1String kAccentSkyBright{"#7DD3FC"};
inline constexpr QLatin1String kAccentSkyDark{"#0284C7"};
inline constexpr QLatin1String kAccentSkyBg{"#0C3654"};

inline constexpr QLatin1String kAccentEmerald{"#34D399"};
inline constexpr QLatin1String kAccentEmeraldMid{"#10B981"};
inline constexpr QLatin1String kAccentEmeraldDark{"#059669"};
inline constexpr QLatin1String kAccentEmeraldBorder{"#1E5A46"};
inline constexpr QLatin1String kAccentEmeraldBg{"#102A22"};

inline constexpr QLatin1String kAccentAmber{"#FBBF24"};
inline constexpr QLatin1String kAccentAmberDark{"#D97706"};
inline constexpr QLatin1String kAccentRose{"#FB7185"};
inline constexpr QLatin1String kAccentViolet{"#A78BFA"};

// --- QColor Convenience Accessors ---
inline QColor colorBgPanel() noexcept { return QColor(0x10, 0x16, 0x22); }
inline QColor colorBgCard() noexcept { return QColor(0x18, 0x1E, 0x2B); }
inline QColor colorBorderDefault() noexcept { return QColor(0x33, 0x41, 0x55); }
inline QColor colorTextPrimary() noexcept { return QColor(0xF1, 0xF5, 0xF9); }
inline QColor colorTextMuted() noexcept { return QColor(0x94, 0xA3, 0xB8); }
inline QColor colorAccentSky() noexcept { return QColor(0x38, 0xBD, 0xF8); }
inline QColor colorAccentEmerald() noexcept { return QColor(0x34, 0xD3, 0x99); }
inline QColor colorAccentAmber() noexcept { return QColor(0xFB, 0xBF, 0x24); }
inline QColor colorAccentRose() noexcept { return QColor(0xFB, 0x71, 0x85); }

/**
 * Applies `qss` to `widget` ONLY when it differs from the previously cached stylesheet.
 * Eliminates expensive Qt QSS re-parsing and layout repolishing inside 30 Hz telemetry loops.
 * Returns true if `QWidget::setStyleSheet` was actually invoked.
 */
inline bool setStyleSheetIfChanged(QWidget* widget, const QString& qss)
{
	if (!widget) { return false; }
	static constexpr const char* kCacheProp = "_ol_qss_cache";
	const QVariant cached = widget->property(kCacheProp);
	if (cached.isValid() && cached.toString() == qss)
	{
		return false;
	}
	widget->setProperty(kCacheProp, qss);
	widget->setStyleSheet(qss);
	return true;
}

/**
 * Builds a consistent Studio status/pill badge QSS rule.
 */
inline QString pillBadgeStyle(
	QLatin1String bgHex,
	QLatin1String fgHex,
	QLatin1String borderHex,
	int radiusPx = 6,
	int fontPx = 13,
	int padV = 4,
	int padH = 12,
	int weight = 700,
	int minWidthPx = 0)
{
	QString qss = QStringLiteral(
		"background: %1; color: %2; border: 1px solid %3; border-radius: %4px;"
		"padding: %5px %6px; font-size: %7px; font-weight: %8;")
		.arg(bgHex, fgHex, borderHex)
		.arg(radiusPx)
		.arg(padV)
		.arg(padH)
		.arg(fontPx)
		.arg(weight);
	if (minWidthPx > 0)
	{
		qss += QStringLiteral(" min-width: %1px;").arg(minWidthPx);
	}
	return qss;
}

/**
 * Builds a consistent dashed empty-state card QSS rule for racks/decks.
 */
inline QString emptyStateCardStyle(QLatin1String objectName, int radiusPx = 8)
{
	return QStringLiteral("QFrame#%1 { background: %2; border: 1px dashed %3; border-radius: %4px; }")
		.arg(objectName, kBgCard, kBorderDefault)
		.arg(radiusPx);
}

} // namespace lmms::gui::StudioTheme

#endif // OPENLOOPS_STUDIO_THEME_H
