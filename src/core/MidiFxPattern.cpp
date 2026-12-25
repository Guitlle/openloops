/*
 * MidiFxPattern.cpp - Live Pattern mini-notation & Tonnetz compiler + zero-allocation RT evaluator
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "MidiFxInternal.h"

namespace lmms
{

using namespace midifx_detail;

// ============================================================================
// Live Pattern Mini-Notation Compiler & Zero-Allocation RT Evaluator
// ============================================================================

struct MidiFxChain::PatternEngine
{
	static uint16_t gcd16(uint16_t a, uint16_t b) noexcept
	{
		while (b != 0)
		{
			const uint16_t t = static_cast<uint16_t>(a % b);
			a = b;
			b = t;
		}
		return a == 0 ? 1 : a;
	}

	static uint16_t lcmClamped(uint16_t a, uint16_t b) noexcept
	{
		if (a <= 1) { return std::max<uint16_t>(1, b); }
		if (b <= 1) { return a; }
		const uint32_t g = gcd16(a, b);
		const uint32_t prod = (static_cast<uint32_t>(a) / g) * static_cast<uint32_t>(b);
		return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, prod)));
	}

	template <size_t MaxNodes>
	struct Parser
	{
		QStringView src;
		int pos = 0;
		bool scalarOnly = false;
		CompiledPatternTree<MaxNodes>& tree;
		QString* errOut = nullptr;
		const QHash<QString, int>* customMnemonics = nullptr;

		void setError(const QString& msg)
		{
			if (errOut && errOut->isEmpty())
			{
				*errOut = msg;
			}
		}

		int16_t allocNode(PatternNodeKind kind)
		{
			if (tree.nodeCount >= MaxNodes)
			{
				setError(QStringLiteral("Pattern exceeds node limit (%1)").arg(MaxNodes));
				return -1;
			}
			const int16_t idx = static_cast<int16_t>(tree.nodeCount++);
			tree.nodes[static_cast<size_t>(idx)] = PatternNode{};
			tree.nodes[static_cast<size_t>(idx)].kind = kind;
			return idx;
		}

		void skipDelims()
		{
			while (pos < src.size())
			{
				const QChar ch = src[pos];
				if (ch.isSpace() || ch == QLatin1Char(','))
				{
					++pos;
				}
				else
				{
					break;
				}
			}
		}

		void skipSpacesOnly()
		{
			while (pos < src.size() && src[pos].isSpace())
			{
				++pos;
			}
		}

		static bool isDelimiterOrStop(QChar ch)
		{
			return ch.isSpace()
				|| ch == QLatin1Char(',')
				|| ch == QLatin1Char('|')
				|| ch == QLatin1Char('[') || ch == QLatin1Char(']')
				|| ch == QLatin1Char('<') || ch == QLatin1Char('>')
				|| ch == QLatin1Char('(') || ch == QLatin1Char(')')
				|| ch == QLatin1Char('{') || ch == QLatin1Char('}')
				|| ch == QLatin1Char('*') || ch == QLatin1Char('@')
				|| ch == QLatin1Char('/') || ch == QLatin1Char('?')
				|| ch == QLatin1Char('\'') || ch == QLatin1Char('`') || ch == QLatin1Char('^');
		}

		bool parseSignedFloat(float& outVal, bool allowFraction)
		{
			const int start = pos;
			if (pos < src.size() && (src[pos] == QLatin1Char('+') || src[pos] == QLatin1Char('-')))
			{
				++pos;
			}
			bool hasDigits = false;
			while (pos < src.size() && src[pos].isDigit())
			{
				hasDigits = true;
				++pos;
			}
			if (pos < src.size() && src[pos] == QLatin1Char('.'))
			{
				++pos;
				bool fracDigits = false;
				while (pos < src.size() && src[pos].isDigit())
				{
					fracDigits = true;
					++pos;
				}
				if (!hasDigits && !fracDigits)
				{
					pos = start;
					return false;
				}
				if (!hasDigits) { hasDigits = fracDigits; }
			}
			if (!hasDigits)
			{
				pos = start;
				return false;
			}
			bool ok = false;
			double val = src.mid(start, pos - start).toDouble(&ok);
			if (!ok)
			{
				pos = start;
				return false;
			}
			if (allowFraction && pos < src.size() && src[pos] == QLatin1Char('/'))
			{
				const int slashPos = pos;
				++pos;
				const int denStart = pos;
				while (pos < src.size() && (src[pos].isDigit() || src[pos] == QLatin1Char('.')))
				{
					++pos;
				}
				if (pos > denStart)
				{
					bool denOk = false;
					const double den = src.mid(denStart, pos - denStart).toDouble(&denOk);
					if (denOk && den > 1e-6)
					{
						val /= den;
					}
					else
					{
						pos = slashPos;
					}
				}
				else
				{
					pos = slashPos;
				}
			}
			outVal = static_cast<float>(val);
			return true;
		}

		bool parseSignedInt(int& outInt)
		{
			const int start = pos;
			if (pos < src.size() && (src[pos] == QLatin1Char('+') || src[pos] == QLatin1Char('-')))
			{
				++pos;
			}
			const int digitStart = pos;
			while (pos < src.size() && src[pos].isDigit())
			{
				++pos;
			}
			if (pos == digitStart)
			{
				pos = start;
				return false;
			}
			bool ok = false;
			const int v = src.mid(start, pos - start).toInt(&ok);
			if (!ok)
			{
				pos = start;
				return false;
			}
			outInt = v;
			return true;
		}

		bool parseDrumMnemonic(float& outVal, bool& outIsLiteralMidi, bool& outHasOctave, uint8_t& outVelPct)
		{
			if (pos >= src.size() || !src[pos].isLetter()) { return false; }
			int end = pos;
			while (end < src.size() && !isDelimiterOrStop(src[end]))
			{
				++end;
			}
			const QStringView tok = src.mid(pos, end - pos);
			if (tok.isEmpty()) { return false; }

			// Single-hit anchor-relative rhythm tokens (X = accent, x = normal, o = ghost)
			if (tok == QLatin1String("X"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 130;
				return true;
			}
			if (tok == QLatin1String("x"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 100;
				return true;
			}
			if (tok == QLatin1String("o") || tok == QLatin1String("O"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 58;
				return true;
			}

			// Instrument-defined custom pad mnemonics (e.g., DrumRack 8-bank pads) take priority
			const QString low = tok.toString().toLower();
			int drumMidi = -1;
			if (customMnemonics && !customMnemonics->isEmpty())
			{
				const auto it = customMnemonics->constFind(low);
				if (it != customMnemonics->constEnd() && it.value() >= 0 && it.value() < NumKeys)
				{
					drumMidi = it.value();
				}
			}

			// Fallback: GM / DrumRack kit mnemonics (Pads 0..15 starting at MIDI 36 = C2)
			if (drumMidi < 0)
			{
			if (low == QLatin1String("bd") || low == QLatin1String("kick") || low == QLatin1String("k")) { drumMidi = 36; }
			else if (low == QLatin1String("rim") || low == QLatin1String("rs")) { drumMidi = 37; }
			else if (low == QLatin1String("sd") || low == QLatin1String("sn") || low == QLatin1String("snare")) { drumMidi = 38; }
			else if (low == QLatin1String("cp") || low == QLatin1String("clap")) { drumMidi = 39; }
			else if (low == QLatin1String("sd2") || low == QLatin1String("sn2")) { drumMidi = 40; }
			else if (low == QLatin1String("lt") || low == QLatin1String("tom1")) { drumMidi = 41; }
			else if (low == QLatin1String("hh") || low == QLatin1String("ch")) { drumMidi = 42; }
			else if (low == QLatin1String("mt") || low == QLatin1String("tom2")) { drumMidi = 43; }
			else if (low == QLatin1String("ph") || low == QLatin1String("fh")) { drumMidi = 44; }
			else if (low == QLatin1String("ht") || low == QLatin1String("tom3")) { drumMidi = 45; }
			else if (low == QLatin1String("oh")) { drumMidi = 46; }
			else if (low == QLatin1String("cl") || low == QLatin1String("perc")) { drumMidi = 47; }
			else if (low == QLatin1String("cr") || low == QLatin1String("crash")) { drumMidi = 48; }
			else if (low == QLatin1String("cr2")) { drumMidi = 49; }
			else if (low == QLatin1String("sh") || low == QLatin1String("shk") || low == QLatin1String("shaker")) { drumMidi = 49; }
			else if (low == QLatin1String("rd") || low == QLatin1String("ride")) { drumMidi = 50; }
			else if (low == QLatin1String("rd2")) { drumMidi = 51; }
			else if (low == QLatin1String("zap") || low == QLatin1String("fx")) { drumMidi = 51; }
			}

			if (drumMidi >= 0)
			{
				pos = end;
				outVal = static_cast<float>(drumMidi);
				outIsLiteralMidi = true;
				outHasOctave = true;
				outVelPct = 100;
				return true;
			}
			return false;
		}

		bool parseNoteLiteral(float& outMidiOrPitchClass, bool& outHasOctave)
		{
			if (pos >= src.size()) { return false; }
			const QChar c0 = src[pos].toLower();
			int basePc = -1;
			switch (c0.unicode())
			{
				case 'c': basePc = 0; break;
				case 'd': basePc = 2; break;
				case 'e': basePc = 4; break;
				case 'f': basePc = 5; break;
				case 'g': basePc = 7; break;
				case 'a': basePc = 9; break;
				case 'b': basePc = 11; break;
				default: return false;
			}
			const int saved = pos;
			++pos;
			int alter = 0;
			while (pos < src.size())
			{
				const QChar ac = src[pos];
				if (ac == QLatin1Char('#') || ac == QLatin1Char('s') || ac == QLatin1Char('S'))
				{
					++alter;
					++pos;
				}
				else if (ac == QLatin1Char('b'))
				{
					--alter;
					++pos;
				}
				else
				{
					break;
				}
			}

			bool hasOct = false;
			int oct = 4;
			if (pos < src.size() && (src[pos].isDigit()
				|| ((src[pos] == QLatin1Char('-') || src[pos] == QLatin1Char('+'))
					&& pos + 1 < src.size() && src[pos + 1].isDigit())))
			{
				if (parseSignedInt(oct))
				{
					hasOct = true;
				}
			}

			if (pos < src.size() && !isDelimiterOrStop(src[pos]))
			{
				pos = saved;
				return false;
			}

			outHasOctave = hasOct;
			if (hasOct)
			{
				const int midi = std::clamp((oct + 1) * 12 + basePc + alter, 0, NumKeys - 1);
				outMidiOrPitchClass = static_cast<float>(midi);
			}
			else
			{
				const int pc = (((basePc + alter) % 12) + 12) % 12;
				outMidiOrPitchClass = static_cast<float>(pc);
			}
			return true;
		}

		int16_t parseElement()
		{
			skipDelims();
			if (pos >= src.size()) { return -1; }

			const QChar ch = src[pos];
			int16_t nodeIdx = -1;

			if (ch == QLatin1Char('['))
			{
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Seq, QLatin1Char(']'));
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					tree.nodes[static_cast<size_t>(nodeIdx)].kind = PatternNodeKind::Rest;
				}
			}
			else if (ch == QLatin1Char('<'))
			{
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Alt, QLatin1Char('>'));
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					setError(QStringLiteral("Empty '<>' alternation"));
					return -1;
				}
			}
			else if (!scalarOnly && (ch == QLatin1Char('(') || ch == QLatin1Char('{')))
			{
				const QChar closeCh = (ch == QLatin1Char('(')) ? QLatin1Char(')') : QLatin1Char('}');
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Chord, closeCh);
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					setError(QStringLiteral("Empty chord '()'"));
					return -1;
				}
			}
			else if (!scalarOnly && (ch == QLatin1Char('~')
				|| (ch == QLatin1Char('.') && (pos + 1 >= src.size() || !src[pos + 1].isDigit()))))
			{
				++pos;
				nodeIdx = allocNode(PatternNodeKind::Rest);
			}
			else if (!scalarOnly && ch == QLatin1Char('_'))
			{
				++pos;
				nodeIdx = allocNode(PatternNodeKind::Tie);
			}
			else
			{
				float numVal = 0.0f;
				if (parseSignedFloat(numVal, scalarOnly))
				{
					if (pos < src.size() && !isDelimiterOrStop(src[pos]))
					{
						setError(QStringLiteral("Unexpected '%1' at col %2").arg(src[pos]).arg(pos + 1));
						return -1;
					}
					nodeIdx = allocNode(PatternNodeKind::Atom);
					if (nodeIdx >= 0)
					{
						tree.nodes[static_cast<size_t>(nodeIdx)].value = numVal;
					}
				}
				else if (!scalarOnly && ch == QLatin1Char('-')
					&& (pos + 1 >= src.size() || isDelimiterOrStop(src[pos + 1])))
				{
					++pos;
					nodeIdx = allocNode(PatternNodeKind::Rest);
				}
				else if (!scalarOnly)
				{
					float drumVal = 0.0f;
					bool drumLit = false;
					bool drumHasOct = false;
					uint8_t drumVelPct = 100;
					if (parseDrumMnemonic(drumVal, drumLit, drumHasOct, drumVelPct))
					{
						nodeIdx = allocNode(PatternNodeKind::Atom);
						if (nodeIdx >= 0)
						{
							auto& n = tree.nodes[static_cast<size_t>(nodeIdx)];
							n.isLiteralMidi = drumLit;
							n.literalHasOctave = drumHasOct;
							n.value = drumVal;
							n.atomVelPct = drumVelPct;
						}
					}
					else
					{
						float noteVal = 0.0f;
						bool hasOct = false;
						if (parseNoteLiteral(noteVal, hasOct))
						{
							nodeIdx = allocNode(PatternNodeKind::Atom);
							if (nodeIdx >= 0)
							{
								auto& n = tree.nodes[static_cast<size_t>(nodeIdx)];
								n.isLiteralMidi = true;
								n.literalHasOctave = hasOct;
								n.value = noteVal;
							}
						}
						else
						{
							setError(QStringLiteral("Unexpected '%1' at col %2").arg(ch).arg(pos + 1));
							return -1;
						}
					}
				}
				else
				{
					setError(QStringLiteral("Expected number at col %1").arg(pos + 1));
					return -1;
				}
			}

			if (nodeIdx < 0) { return -1; }

			// Postfix modifiers attached without leading whitespace: *N, /N, ?[P], '/`/ ^, @W, (k,n[,rot])
			while (pos < src.size())
			{
				if (src[pos] == QLatin1Char('*'))
				{
					++pos;
					int rep = 1;
					if (!parseSignedInt(rep) || rep < 0)
					{
						setError(QStringLiteral("Expected repeat count after '*' at col %1").arg(pos + 1));
						return -1;
					}
					if (rep == 0)
					{
						tree.nodes[static_cast<size_t>(nodeIdx)].kind = PatternNodeKind::Rest;
						tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount = 1;
					}
					else
					{
						const int combined = static_cast<int>(tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount) * rep;
						tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount =
							static_cast<uint8_t>(std::clamp(combined, 1, 16));
					}
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('/'))
				{
					++pos;
					int slow = 1;
					if (!parseSignedInt(slow) || slow <= 0)
					{
						setError(QStringLiteral("Expected slow divisor > 0 after '/' at col %1").arg(pos + 1));
						return -1;
					}
					const int combined = static_cast<int>(tree.nodes[static_cast<size_t>(nodeIdx)].slowDiv) * slow;
					tree.nodes[static_cast<size_t>(nodeIdx)].slowDiv =
						static_cast<uint8_t>(std::clamp(combined, 1, 16));
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('?'))
				{
					++pos;
					float prob = 0.5f;
					if (pos < src.size() && (src[pos].isDigit() || src[pos] == QLatin1Char('.')))
					{
						if (!parseSignedFloat(prob, false) || prob < 0.0f)
						{
							setError(QStringLiteral("Expected probability after '?' at col %1").arg(pos + 1));
							return -1;
						}
					}
					const int pct = (prob <= 1.0f)
						? static_cast<int>(std::lround(prob * 100.0f))
						: static_cast<int>(std::lround(prob));
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					const int combinedPct = (static_cast<int>(nd.probPct) * std::clamp(pct, 0, 100)) / 100;
					nd.probPct = static_cast<uint8_t>(std::clamp(combinedPct, 0, 100));
				}
				else if (!scalarOnly && (src[pos] == QLatin1Char('\'') || src[pos] == QLatin1Char('^')))
				{
					++pos;
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					nd.octaveShift = static_cast<int8_t>(std::clamp(static_cast<int>(nd.octaveShift) + 1, -4, 4));
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('`'))
				{
					++pos;
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					nd.octaveShift = static_cast<int8_t>(std::clamp(static_cast<int>(nd.octaveShift) - 1, -4, 4));
				}
				else if (src[pos] == QLatin1Char('@'))
				{
					++pos;
					float w = 1.0f;
					if (!parseSignedFloat(w, true) || w <= 0.0f)
					{
						setError(QStringLiteral("Expected positive weight after '@' at col %1").arg(pos + 1));
						return -1;
					}
					tree.nodes[static_cast<size_t>(nodeIdx)].weight = std::clamp(w, 0.0625f, 32.0f);
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('('))
				{
					++pos;
					skipSpacesOnly();
					int k = 0;
					if (!parseSignedInt(k))
					{
						setError(QStringLiteral("Expected Euclidean pulses in '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					skipSpacesOnly();
					if (pos >= src.size() || src[pos] != QLatin1Char(','))
					{
						setError(QStringLiteral("Expected ',' in Euclidean '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					++pos;
					skipSpacesOnly();
					int n = 0;
					if (!parseSignedInt(n) || n <= 0)
					{
						setError(QStringLiteral("Expected Euclidean steps > 0 in '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					int rot = 0;
					skipSpacesOnly();
					if (pos < src.size() && src[pos] == QLatin1Char(','))
					{
						++pos;
						skipSpacesOnly();
						if (!parseSignedInt(rot))
						{
							setError(QStringLiteral("Expected Euclidean rotation in '(k,n,rot)' at col %1").arg(pos + 1));
							return -1;
						}
						skipSpacesOnly();
					}
					if (pos >= src.size() || src[pos] != QLatin1Char(')'))
					{
						setError(QStringLiteral("Unclosed Euclidean '(k,n)'"));
						return -1;
					}
					++pos;

					const int16_t eucIdx = allocNode(PatternNodeKind::Euclid);
					if (eucIdx < 0) { return -1; }
					auto& euc = tree.nodes[static_cast<size_t>(eucIdx)];
					const uint8_t clampedSteps = static_cast<uint8_t>(std::clamp(n, 1, 32));
					euc.euclidSteps = clampedSteps;
					euc.euclidPulses = static_cast<uint8_t>(std::clamp(k, 0, static_cast<int>(clampedSteps)));
					euc.euclidRot = static_cast<int8_t>(std::clamp(rot, -32, 32));
					euc.firstChild = nodeIdx;
					euc.childCount = 1;
					nodeIdx = eucIdx;
				}
				else
				{
					break;
				}
			}

			return nodeIdx;
		}

		int16_t parseSeqSegment(QChar closeChar, bool& hitPipe)
		{
			hitPipe = false;
			const int16_t seqIdx = allocNode(PatternNodeKind::Seq);
			if (seqIdx < 0) { return -1; }

			int16_t prevChild = -1;
			uint16_t count = 0;

			while (true)
			{
				skipDelims();
				if (pos >= src.size())
				{
					if (closeChar != QLatin1Char('\0'))
					{
						setError(QStringLiteral("Unclosed group (missing '%1')").arg(closeChar));
						return -1;
					}
					break;
				}
				const QChar peek = src[pos];
				if (peek == QLatin1Char('|'))
				{
					if (scalarOnly)
					{
						setError(QStringLiteral("Parallel '|' not supported in scalar lane at col %1").arg(pos + 1));
						return -1;
					}
					++pos;
					hitPipe = true;
					break;
				}
				if (closeChar != QLatin1Char('\0') && peek == closeChar)
				{
					++pos;
					break;
				}
				if (peek == QLatin1Char(']') || peek == QLatin1Char('>')
					|| peek == QLatin1Char(')') || peek == QLatin1Char('}'))
				{
					setError(QStringLiteral("Unexpected '%1' at col %2").arg(peek).arg(pos + 1));
					return -1;
				}

				const int16_t childIdx = parseElement();
				if (childIdx < 0)
				{
					return -1;
				}
				if (prevChild < 0)
				{
					tree.nodes[static_cast<size_t>(seqIdx)].firstChild = childIdx;
				}
				else
				{
					tree.nodes[static_cast<size_t>(prevChild)].nextSibling = childIdx;
				}
				prevChild = childIdx;
				++count;
			}

			tree.nodes[static_cast<size_t>(seqIdx)].childCount = count;
			return seqIdx;
		}

		int16_t parseGroup(PatternNodeKind groupKind, QChar closeChar)
		{
			if (groupKind == PatternNodeKind::Seq && !scalarOnly)
			{
				bool hitPipe = false;
				const int16_t firstSeg = parseSeqSegment(closeChar, hitPipe);
				if (firstSeg < 0 || !hitPipe)
				{
					return firstSeg;
				}

				const int16_t stackIdx = allocNode(PatternNodeKind::Stack);
				if (stackIdx < 0) { return -1; }
				tree.nodes[static_cast<size_t>(stackIdx)].firstChild = firstSeg;
				int16_t prevSeg = firstSeg;
				uint16_t layerCount = 1;

				while (hitPipe)
				{
					const int16_t nextSeg = parseSeqSegment(closeChar, hitPipe);
					if (nextSeg < 0) { return -1; }
					// Ignore trailing empty pipe (e.g. while user is mid-typing `bd sd | `)
					if (tree.nodes[static_cast<size_t>(nextSeg)].childCount == 0 && !hitPipe)
					{
						break;
					}
					tree.nodes[static_cast<size_t>(prevSeg)].nextSibling = nextSeg;
					prevSeg = nextSeg;
					++layerCount;
				}

				tree.nodes[static_cast<size_t>(stackIdx)].childCount = layerCount;
				return stackIdx;
			}

			const int16_t groupIdx = allocNode(groupKind);
			if (groupIdx < 0) { return -1; }

			int16_t prevChild = -1;
			uint16_t count = 0;

			while (true)
			{
				skipDelims();
				if (pos >= src.size())
				{
					if (closeChar != QLatin1Char('\0'))
					{
						setError(QStringLiteral("Unclosed group (missing '%1')").arg(closeChar));
						return -1;
					}
					break;
				}
				const QChar peek = src[pos];
				if (closeChar != QLatin1Char('\0') && peek == closeChar)
				{
					++pos;
					break;
				}
				if (peek == QLatin1Char('|') || peek == QLatin1Char(']') || peek == QLatin1Char('>')
					|| peek == QLatin1Char(')') || peek == QLatin1Char('}'))
				{
					setError(QStringLiteral("Unexpected '%1' at col %2").arg(peek).arg(pos + 1));
					return -1;
				}

				const int16_t childIdx = parseElement();
				if (childIdx < 0)
				{
					return -1;
				}
				if (prevChild < 0)
				{
					tree.nodes[static_cast<size_t>(groupIdx)].firstChild = childIdx;
				}
				else
				{
					tree.nodes[static_cast<size_t>(prevChild)].nextSibling = childIdx;
				}
				prevChild = childIdx;
				++count;
			}

			tree.nodes[static_cast<size_t>(groupIdx)].childCount = count;
			return groupIdx;
		}
	};

	template <size_t MaxNodes>
	static uint16_t assignAltStrides(CompiledPatternTree<MaxNodes>& tree, int16_t idx, uint16_t stride) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount) { return 1; }
		PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint16_t slow = std::max<uint16_t>(1, n.slowDiv);
		n.altStride = std::max<uint16_t>(1, stride);

		if (n.kind == PatternNodeKind::Alt)
		{
			const uint16_t k = std::max<uint16_t>(1, n.childCount);
			const uint16_t effStride = static_cast<uint16_t>(
				std::min<uint32_t>(256u, static_cast<uint32_t>(n.altStride) * static_cast<uint32_t>(slow)));
			n.altStride = effStride;
			const uint16_t childStride = static_cast<uint16_t>(
				std::min<uint32_t>(256u, static_cast<uint32_t>(effStride) * static_cast<uint32_t>(k)));
			uint16_t childLcm = 1;
			for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				childLcm = lcmClamped(childLcm, assignAltStrides(tree, c, childStride));
			}
			const uint32_t total = static_cast<uint32_t>(slow) * static_cast<uint32_t>(k) * static_cast<uint32_t>(childLcm);
			return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, total)));
		}

		const uint16_t childStride = static_cast<uint16_t>(
			std::min<uint32_t>(256u, static_cast<uint32_t>(n.altStride) * static_cast<uint32_t>(slow)));
		uint16_t lcm = 1;
		for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
		{
			lcm = lcmClamped(lcm, assignAltStrides(tree, c, childStride));
		}
		const uint32_t total = static_cast<uint32_t>(slow) * static_cast<uint32_t>(lcm);
		return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, total)));
	}

	// ------------------------------------------------------------------------
	// Tonnetz / Neo-Riemannian Text Preprocessor: tz(<start>: <walk>)
	// ------------------------------------------------------------------------
	enum class TonnetzMode : uint8_t { Chord = 0, Root = 1, Top = 2, Arp = 3, ArpDown = 4, ArpUpDown = 5, Arp8 = 6, Mid = 7, Custom = 8 };
	enum class TonnetzFlavor : uint8_t { Triad = 0, Seventh = 1, Dom7 = 2, Ninth = 3, Sus2 = 4, Sus4 = 5, HalfDim = 6, Dim7 = 7 };

	static QString midiToLiteral(int midi)
	{
		static constexpr const char* kNames[12] = {
			"c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"
		};
		const int m = std::clamp(midi, 0, NumKeys - 1);
		const int pc = m % 12;
		const int oct = (m / 12) - 1;
		return QStringLiteral("%1%2").arg(QLatin1String(kNames[pc])).arg(oct);
	}

	static bool parseTonnetzHeader(
		const QString& rawHeader, int& outRootPc, bool& outIsMinor,
		TonnetzFlavor& outFlavor, TonnetzMode& outMode, QString& outCustomTemplate, QString* errOut)
	{
		QString h = rawHeader.trimmed();
		outCustomTemplate.clear();
		if (h.isEmpty())
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: empty start triad before ':'"); }
			return false;
		}

		outMode = TonnetzMode::Chord;
		const int atPos = h.indexOf(QLatin1Char('@'));
		if (atPos >= 0)
		{
			const QString rawMode = h.mid(atPos + 1).trimmed();
			h = h.left(atPos).trimmed();
			if (rawMode.startsWith(QLatin1Char('{')))
			{
				if (!rawMode.endsWith(QLatin1Char('}')))
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed '@{...}' template"); }
					return false;
				}
				outCustomTemplate = rawMode.mid(1, rawMode.size() - 2).trimmed();
				if (outCustomTemplate.isEmpty())
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: empty '@{...}' template"); }
					return false;
				}
				outMode = TonnetzMode::Custom;
			}
			else
			{
				const QString modeStr = rawMode.toLower();
				if (modeStr == QLatin1String("root") || modeStr == QLatin1String("bass")) { outMode = TonnetzMode::Root; }
				else if (modeStr == QLatin1String("top") || modeStr == QLatin1String("melody")) { outMode = TonnetzMode::Top; }
				else if (modeStr == QLatin1String("mid") || modeStr == QLatin1String("middle")) { outMode = TonnetzMode::Mid; }
				else if (modeStr == QLatin1String("arp") || modeStr == QLatin1String("arpu")) { outMode = TonnetzMode::Arp; }
				else if (modeStr == QLatin1String("arpd") || modeStr == QLatin1String("down")) { outMode = TonnetzMode::ArpDown; }
				else if (modeStr == QLatin1String("arpud") || modeStr == QLatin1String("wave")) { outMode = TonnetzMode::ArpUpDown; }
				else if (modeStr == QLatin1String("arp8") || modeStr == QLatin1String("cascade")) { outMode = TonnetzMode::Arp8; }
				else if (modeStr == QLatin1String("chord") || modeStr == QLatin1String("triad")) { outMode = TonnetzMode::Chord; }
				else
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unknown mode '@%1' (use @root, @mid, @top, @arp, @arpd, @arpud, @arp8, or @{...})").arg(modeStr); }
					return false;
				}
			}
		}

		if (h.isEmpty())
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: missing start triad"); }
			return false;
		}

		int idx = 0;
		const QChar c0 = h[idx].toLower();
		int basePc = -1;
		switch (c0.unicode())
		{
			case 'c': basePc = 0; break;
			case 'd': basePc = 2; break;
			case 'e': basePc = 4; break;
			case 'f': basePc = 5; break;
			case 'g': basePc = 7; break;
			case 'a': basePc = 9; break;
			case 'b': basePc = 11; break;
			default:
				if (errOut) { *errOut = QStringLiteral("Tonnetz: invalid root '%1'").arg(h); }
				return false;
		}
		++idx;

		int alter = 0;
		while (idx < h.size())
		{
			const QChar ac = h[idx];
			if (ac == QLatin1Char('#') || ac == QLatin1Char('s') || ac == QLatin1Char('S'))
			{
				++alter;
				++idx;
			}
			else if (ac == QLatin1Char('b'))
			{
				--alter;
				++idx;
			}
			else
			{
				break;
			}
		}
		outRootPc = (((basePc + alter) % 12) + 12) % 12;

		const QString qual = h.mid(idx).trimmed().toLower();
		outIsMinor = false;
		outFlavor = TonnetzFlavor::Triad;
		if (qual.isEmpty() || qual == QLatin1String("maj") || qual == QLatin1String("tri"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Triad;
		}
		else if (qual == QLatin1String("m") || qual == QLatin1String("min"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Triad;
		}
		else if (qual == QLatin1String("m7") || qual == QLatin1String("min7"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Seventh;
		}
		else if (qual == QLatin1String("maj7"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Seventh;
		}
		else if (qual == QLatin1String("7"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Dom7;
		}
		else if (qual == QLatin1String("m9") || qual == QLatin1String("min9"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Ninth;
		}
		else if (qual == QLatin1String("maj9") || qual == QLatin1String("9"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Ninth;
		}
		else if (qual == QLatin1String("sus2"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Sus2;
		}
		else if (qual == QLatin1String("sus4") || qual == QLatin1String("sus"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Sus4;
		}
		else if (qual == QLatin1String("m7b5") || qual == QLatin1String("hd"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::HalfDim;
		}
		else if (qual == QLatin1String("dim7") || qual == QLatin1String("dim"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Dim7;
		}
		else
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: unsupported triad quality '%1'").arg(qual); }
			return false;
		}
		return true;
	}

	static void splitTonnetzStepFlavor(
		const QString& rawTok, TonnetzFlavor defaultFlavor,
		QString& outOpsUpper, TonnetzFlavor& outFlavor)
	{
		outFlavor = defaultFlavor;
		const QString low = rawTok.toLower();
		struct SuffixRule { const char* sfx; TonnetzFlavor flv; };
		static constexpr SuffixRule kRules[] = {
			{ "m7b5", TonnetzFlavor::HalfDim },
			{ "dim7", TonnetzFlavor::Dim7 },
			{ "maj9", TonnetzFlavor::Ninth },
			{ "maj7", TonnetzFlavor::Seventh },
			{ "sus4", TonnetzFlavor::Sus4 },
			{ "sus2", TonnetzFlavor::Sus2 },
			{ "dim",  TonnetzFlavor::Dim7 },
			{ "tri",  TonnetzFlavor::Triad },
			{ "m9",   TonnetzFlavor::Ninth },
			{ "m7",   TonnetzFlavor::Seventh },
			{ "hd",   TonnetzFlavor::HalfDim },
			{ "9",    TonnetzFlavor::Ninth },
			{ "7",    TonnetzFlavor::Dom7 }
		};
		for (const auto& rule : kRules)
		{
			const QLatin1String sfx(rule.sfx);
			if (low.endsWith(sfx) && low.size() > sfx.size())
			{
				outFlavor = rule.flv;
				outOpsUpper = rawTok.left(rawTok.size() - sfx.size()).toUpper();
				return;
			}
		}
		outOpsUpper = rawTok.toUpper();
	}

	static bool applyTonnetzOp(QChar opUpper, int& rootPc, bool& isMinor)
	{
		switch (opUpper.unicode())
		{
			case 'P': // Parallel: C <-> Cm
				isMinor = !isMinor;
				return true;
			case 'R': // Relative: C <-> Am
				rootPc = (rootPc + (isMinor ? 3 : 9)) % 12;
				isMinor = !isMinor;
				return true;
			case 'L': // Leading-tone (Leittonwechsel): C <-> Em
				rootPc = (rootPc + (isMinor ? 8 : 4)) % 12;
				isMinor = !isMinor;
				return true;
			case 'N': // Nebenverwandt (RLP): C <-> Fm
				rootPc = (rootPc + (isMinor ? 7 : 5)) % 12;
				isMinor = !isMinor;
				return true;
			case 'S': // Slide (LPR): C <-> C#m
				rootPc = (rootPc + (isMinor ? 11 : 1)) % 12;
				isMinor = !isMinor;
				return true;
			case 'X': // Hexatonic pole (LPL): C <-> Abm
				rootPc = (rootPc + (isMinor ? 4 : 8)) % 12;
				isMinor = !isMinor;
				return true;
			default:
				return false;
		}
	}

	static int nearestMidiForPc(int targetPc, int refMidi)
	{
		int best = refMidi;
		int bestDist = 999;
		const int baseOct = std::max(0, (refMidi / 12) - 1);
		for (int o = baseOct; o <= baseOct + 2; ++o)
		{
			const int cand = o * 12 + targetPc;
			if (cand < 12 || cand > 115) { continue; }
			const int d = std::abs(cand - refMidi);
			if (d < bestDist)
			{
				bestDist = d;
				best = cand;
			}
		}
		return best;
	}

	static std::vector<int> flavorPitchClasses(int rootPc, bool isMinor, TonnetzFlavor flavor)
	{
		const int third = (rootPc + (isMinor ? 3 : 4)) % 12;
		const int fifth = (rootPc + 7) % 12;
		switch (flavor)
		{
			case TonnetzFlavor::Triad:
				return { rootPc, third, fifth };
			case TonnetzFlavor::Seventh:
				return { rootPc, third, fifth, (rootPc + (isMinor ? 10 : 11)) % 12 };
			case TonnetzFlavor::Dom7:
				return { rootPc, third, fifth, (rootPc + 10) % 12 };
			case TonnetzFlavor::Ninth:
				return { rootPc, third, fifth, (rootPc + (isMinor ? 10 : 11)) % 12, (rootPc + 2) % 12 };
			case TonnetzFlavor::Sus2:
				return { rootPc, (rootPc + 2) % 12, fifth };
			case TonnetzFlavor::Sus4:
				return { rootPc, (rootPc + 5) % 12, fifth };
			case TonnetzFlavor::HalfDim:
				return { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 10) % 12 };
			case TonnetzFlavor::Dim7:
				return { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 9) % 12 };
		}
		return { rootPc, third, fifth };
	}

	static std::vector<int> initialChordVoicing(
		int rootPc, bool isMinor, TonnetzFlavor flavor, int baseOctave)
	{
		const int rootMidi = std::clamp((baseOctave + 1) * 12 + rootPc, 24, 96);
		const int thirdInt = isMinor ? 3 : 4;
		const int sevInt = isMinor ? 10 : 11;
		switch (flavor)
		{
			case TonnetzFlavor::Triad:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7 };
			case TonnetzFlavor::Seventh:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt };
			case TonnetzFlavor::Dom7:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + 10 };
			case TonnetzFlavor::Ninth:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt, rootMidi + 14 };
			case TonnetzFlavor::Sus2:
				return { rootMidi, rootMidi + 2, rootMidi + 7 };
			case TonnetzFlavor::Sus4:
				return { rootMidi, rootMidi + 5, rootMidi + 7 };
			case TonnetzFlavor::HalfDim:
				return { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 10 };
			case TonnetzFlavor::Dim7:
				return { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 9 };
		}
		return { rootMidi, rootMidi + thirdInt, rootMidi + 7 };
	}

	static std::vector<int> voiceLeadCloseSet(
		const std::vector<int>& pcsIn, const std::vector<int>& prev, int homeCenter)
	{
		std::vector<int> pcs = pcsIn;
		std::sort(pcs.begin(), pcs.end());
		pcs.erase(std::unique(pcs.begin(), pcs.end()), pcs.end());
		const int n = static_cast<int>(pcs.size());
		if (n == 0) { return prev; }

		const int baseOct = std::clamp((homeCenter / 12) - 1, 1, 7);
		std::vector<int> best;
		int bestCost = 10000000;

		for (int oct = baseOct; oct <= baseOct + 2; ++oct)
		{
			for (int rot = 0; rot < n; ++rot)
			{
				std::vector<int> cand;
				cand.reserve(static_cast<size_t>(n));
				int cur = oct * 12 + pcs[static_cast<size_t>(rot)];
				if (cur < 12 || cur > 108) { continue; }
				cand.push_back(cur);
				for (int k = 1; k < n; ++k)
				{
					const int pc = pcs[static_cast<size_t>((rot + k) % n)];
					int next = ((cur / 12) * 12) + pc;
					if (next <= cur) { next += 12; }
					cand.push_back(next);
					cur = next;
				}
				if (cand.back() > 115) { continue; }

				int moveCost = 0;
				if (!prev.empty())
				{
					if (prev.size() == cand.size())
					{
						for (size_t i = 0; i < cand.size(); ++i)
						{
							moveCost += std::abs(cand[i] - prev[i]);
						}
					}
					else
					{
						int sumA = 0;
						for (int c : cand)
						{
							int d = 999;
							for (int p : prev) { d = std::min(d, std::abs(c - p)); }
							sumA += d;
						}
						int sumB = 0;
						for (int p : prev)
						{
							int d = 999;
							for (int c : cand) { d = std::min(d, std::abs(c - p)); }
							sumB += d;
						}
						moveCost = (sumA + sumB) / 2;
					}
					// Keep outer voices (top melody & bottom bass) cohesive
					moveCost += std::abs(cand.back() - prev.back()) * 2;
					moveCost += std::abs(cand.front() - prev.front());
				}

				int sumMidi = 0;
				for (int m : cand) { sumMidi += m; }
				const int centroid = sumMidi / n;
				const int drift = std::abs(centroid - homeCenter);
				const int driftPenalty = (drift > 2) ? (drift - 2) * 3 : 0;
				const int total = moveCost * 4 + driftPenalty;

				if (total < bestCost)
				{
					bestCost = total;
					best = std::move(cand);
				}
			}
		}
		return best.empty() ? prev : best;
	}

	static std::vector<int> voiceLeadChord(
		int rootPc, bool isMinor, TonnetzFlavor flavor,
		const std::vector<int>& prev, int homeCenter)
	{
		const std::vector<int> pcs = flavorPitchClasses(rootPc, isMinor, flavor);
		if (flavor == TonnetzFlavor::Ninth && pcs.size() == 5)
		{
			// Voice-lead the 4-note 7th core smoothly, then place the 9th cleanly in the upper register
			std::vector<int> corePcs(pcs.begin(), pcs.begin() + 4);
			std::vector<int> prevCore = (prev.size() >= 4)
				? std::vector<int>(prev.begin(), prev.begin() + 4)
				: prev;
			std::vector<int> voiced = voiceLeadCloseSet(corePcs, prevCore, homeCenter);
			if (voiced.size() >= 2)
			{
				const int ninthPc = pcs[4];
				const int refTop = prev.empty() ? (voiced.back() + 2) : prev.back();
				int ninthMidi = nearestMidiForPc(ninthPc, refTop);
				while (ninthMidi <= voiced[1]) { ninthMidi += 12; }
				if (ninthMidi > voiced.back() + 7 && ninthMidi - 12 > voiced[1]) { ninthMidi -= 12; }
				if (std::find(voiced.begin(), voiced.end(), ninthMidi) == voiced.end())
				{
					voiced.push_back(ninthMidi);
				}
				std::sort(voiced.begin(), voiced.end());
			}
			return voiced;
		}
		return voiceLeadCloseSet(pcs, prev, homeCenter);
	}

	static int chordToneMidi(const std::vector<int>& mids, int idx)
	{
		const int n = static_cast<int>(mids.size());
		if (n <= 0) { return 60; }
		int oct = idx / n;
		int rem = idx % n;
		if (rem < 0)
		{
			rem += n;
			--oct;
		}
		return std::clamp(mids[static_cast<size_t>(rem)] + oct * 12, 12, 115);
	}

	static QString expandCustomTonnetzTemplate(const QString& tmpl, const std::vector<int>& mids)
	{
		QString out;
		out.reserve(tmpl.size() * 3 + 4);
		out.append(QLatin1Char('['));
		int i = 0;
		const int n = tmpl.size();
		while (i < n)
		{
			const QChar ch = tmpl[i];
			// Preserve postfix modifiers (*N, /N, @W) verbatim with their numeric argument
			if (ch == QLatin1Char('*') || ch == QLatin1Char('/') || ch == QLatin1Char('@'))
			{
				out.append(ch);
				++i;
				while (i < n && (tmpl[i].isDigit() || tmpl[i] == QLatin1Char('.')))
				{
					out.append(tmpl[i]);
					++i;
				}
				continue;
			}
			// Signed integer chord-tone index (e.g., 0, 1, 2, 3, -1)
			if (ch.isDigit() || (ch == QLatin1Char('-') && i + 1 < n && tmpl[i + 1].isDigit()))
			{
				const int start = i;
				if (ch == QLatin1Char('-')) { ++i; }
				while (i < n && tmpl[i].isDigit()) { ++i; }
				bool ok = false;
				const int idx = tmpl.mid(start, i - start).toInt(&ok);
				if (ok)
				{
					out.append(midiToLiteral(chordToneMidi(mids, idx)));
				}
				else
				{
					out.append(tmpl.mid(start, i - start));
				}
				continue;
			}
			out.append(ch);
			++i;
		}
		out.append(QLatin1Char(']'));
		return out;
	}

	static QString emitTonnetzStep(
		int rootPc, TonnetzMode mode,
		const QString& customTemplate, const std::vector<int>& mids, int baseOctave)
	{
		if (mode == TonnetzMode::Root)
		{
			const int targetRef = std::clamp((baseOctave + 1) * 12 + 4, 24, 96);
			return midiToLiteral(nearestMidiForPc(rootPc, targetRef));
		}

		if (mids.empty()) { return QStringLiteral("~"); }

		if (mode == TonnetzMode::Mid)
		{
			return midiToLiteral(mids[std::min<size_t>(1, mids.size() - 1)]);
		}
		if (mode == TonnetzMode::Top)
		{
			return midiToLiteral(mids.back());
		}
		if (mode == TonnetzMode::Custom)
		{
			return expandCustomTonnetzTemplate(customTemplate, mids);
		}

		auto toList = [](const std::vector<int>& v) {
			QStringList s;
			s.reserve(static_cast<int>(v.size()));
			for (int m : v) { s.append(midiToLiteral(m)); }
			return s;
		};

		if (mode == TonnetzMode::Arp)
		{
			return QStringLiteral("[%1]").arg(toList(mids).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::ArpDown)
		{
			std::vector<int> rev(mids.rbegin(), mids.rend());
			return QStringLiteral("[%1]").arg(toList(rev).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::ArpUpDown)
		{
			std::vector<int> wave = (mids.size() >= 4)
				? std::vector<int>{ mids[0], mids[1], mids[2], mids[3] }
				: std::vector<int>{ mids[0], mids[1], mids[2], mids[1] };
			return QStringLiteral("[%1]").arg(toList(wave).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::Arp8)
		{
			const int hi0 = std::min(115, mids[0] + 12);
			const int hi1 = std::min(115, mids[std::min<size_t>(1, mids.size() - 1)] + 12);
			std::vector<int> casc = (mids.size() >= 4)
				? std::vector<int>{ mids[0], mids[1], mids[2], mids[3], hi0, mids[3], mids[2], mids[1] }
				: std::vector<int>{ mids[0], mids[1], mids[2], hi0, hi1, hi0, mids[2], mids[1] };
			return QStringLiteral("[%1]").arg(toList(casc).join(QLatin1Char(' ')));
		}
		return QStringLiteral("(%1)").arg(toList(mids).join(QLatin1Char(',')));
	}

	static bool expandSingleTonnetz(
		const QString& body, int baseOctave, QString& outExpanded, QString* errOut)
	{
		const int colonPos = body.indexOf(QLatin1Char(':'));
		if (colonPos < 0)
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: expected 'tz(<start>: <walk>)'"); }
			return false;
		}

		int homeRoot = 0;
		bool homeMinor = false;
		TonnetzFlavor homeFlavor = TonnetzFlavor::Triad;
		TonnetzMode mode = TonnetzMode::Chord;
		QString customTemplate;
		if (!parseTonnetzHeader(body.left(colonPos), homeRoot, homeMinor, homeFlavor, mode, customTemplate, errOut))
		{
			return false;
		}

		const QString walk = body.mid(colonPos + 1);
		int curRoot = homeRoot;
		bool curMinor = homeMinor;
		TonnetzFlavor curFlavor = homeFlavor;
		std::vector<int> voiced = initialChordVoicing(homeRoot, homeMinor, homeFlavor, baseOctave);
		int sumHome = 0;
		for (int m : voiced) { sumHome += m; }
		const int homeCenter = voiced.empty() ? 60 : (sumHome / static_cast<int>(voiced.size()));

		QString out;
		out.reserve(walk.size() * 4 + 8);
		out.append(QLatin1Char('['));

		int stepIdx = 0;
		int lastRandOp = -1;
		int i = 0;
		const int n = walk.size();
		while (i < n)
		{
			const QChar ch = walk[i];
			if (ch.isSpace() || ch == QLatin1Char('[') || ch == QLatin1Char(']')
				|| ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('|')
				|| ch == QLatin1Char('~') || ch == QLatin1Char('_') || ch == QLatin1Char(','))
			{
				out.append(ch);
				++i;
				continue;
			}

			// Preserve postfix modifiers (*N, /N, @W, (k,n)) directly after a token or group
			if (ch == QLatin1Char('*') || ch == QLatin1Char('/') || ch == QLatin1Char('@'))
			{
				out.append(ch);
				++i;
				while (i < n && (walk[i].isDigit() || walk[i] == QLatin1Char('.')))
				{
					out.append(walk[i]);
					++i;
				}
				continue;
			}
			if (ch == QLatin1Char('('))
			{
				int closeP = walk.indexOf(QLatin1Char(')'), i);
				if (closeP < 0)
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed '(' inside walk"); }
					return false;
				}
				out.append(walk.mid(i, closeP - i + 1));
				i = closeP + 1;
				continue;
			}

			// Read transform token + optional per-step flavor suffix (e.g., PR7, NPmaj7, Pdim7, Rm7b5, L9)
			const int start = i;
			while (i < n && !walk[i].isSpace()
				&& walk[i] != QLatin1Char('[') && walk[i] != QLatin1Char(']')
				&& walk[i] != QLatin1Char('<') && walk[i] != QLatin1Char('>')
				&& walk[i] != QLatin1Char('|') && walk[i] != QLatin1Char(',')
				&& walk[i] != QLatin1Char('*') && walk[i] != QLatin1Char('/')
				&& walk[i] != QLatin1Char('@') && walk[i] != QLatin1Char('(')
				&& walk[i] != QLatin1Char('~') && walk[i] != QLatin1Char('_'))
			{
				++i;
			}
			const QString tok = walk.mid(start, i - start);
			QString up;
			TonnetzFlavor stepFlavor = homeFlavor;
			splitTonnetzStepFlavor(tok, homeFlavor, up, stepFlavor);

			bool changed = false;
			if (up == QLatin1String(".") || up == QLatin1String("0"))
			{
				if (stepFlavor != curFlavor)
				{
					changed = true;
				}
			}
			else if (up == QLatin1String("H"))
			{
				curRoot = homeRoot;
				curMinor = homeMinor;
				changed = true;
				lastRandOp = -1;
			}
			else if (up == QLatin1String("?"))
			{
				static constexpr QChar kRandOps[3] = { QLatin1Char('P'), QLatin1Char('L'), QLatin1Char('R') };
				uint32_t h = static_cast<uint32_t>(stepIdx * 2654435761u)
					^ static_cast<uint32_t>((homeRoot + 1) * 2246822519u)
					^ static_cast<uint32_t>((curRoot + 3) * 3266489917u)
					^ (curMinor ? 0x9E3779B9u : 0x85EBCA6Bu);
				h ^= h >> 13;
				h *= 0x5bd1e995u;
				h ^= h >> 15;
				int pick = static_cast<int>(h % 3u);
				if (pick == lastRandOp) { pick = (pick + 1) % 3; }
				lastRandOp = pick;
				applyTonnetzOp(kRandOps[pick], curRoot, curMinor);
				changed = true;
			}
			else
			{
				for (const QChar op : up)
				{
					if (!applyTonnetzOp(op, curRoot, curMinor))
					{
						if (errOut) { *errOut = QStringLiteral("Tonnetz: unknown transform '%1'").arg(tok); }
						return false;
					}
				}
				changed = true;
				lastRandOp = -1;
			}

			if (changed)
			{
				voiced = voiceLeadChord(curRoot, curMinor, stepFlavor, voiced, homeCenter);
				curFlavor = stepFlavor;
			}

			out.append(emitTonnetzStep(curRoot, mode, customTemplate, voiced, baseOctave));
			++stepIdx;
		}

		if (stepIdx == 0)
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: empty walk after ':'"); }
			return false;
		}
		out.append(QLatin1Char(']'));
		outExpanded = out;
		return true;
	}

	static bool expandTonnetzExpressions(
		const QString& input, int baseOctave, QString& output, QString* errOut)
	{
		if (!input.contains(QLatin1String("tz("), Qt::CaseInsensitive))
		{
			output = input;
			return true;
		}

		QString result;
		result.reserve(input.size() * 2);
		int pos = 0;
		const int n = input.size();
		while (pos < n)
		{
			const bool atWordBoundary = (pos == 0) || (!input[pos - 1].isLetterOrNumber() && input[pos - 1] != QLatin1Char('_'));
			if (atWordBoundary && pos + 3 <= n
				&& input[pos].toLower() == QLatin1Char('t')
				&& input[pos + 1].toLower() == QLatin1Char('z')
				&& input[pos + 2] == QLatin1Char('('))
			{
				int depth = 1;
				int j = pos + 3;
				while (j < n && depth > 0)
				{
					if (input[j] == QLatin1Char('(')) { ++depth; }
					else if (input[j] == QLatin1Char(')')) { --depth; }
					++j;
				}
				if (depth != 0)
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed 'tz('"); }
					return false;
				}
				const QString body = input.mid(pos + 3, j - (pos + 3) - 1);
				QString expanded;
				if (!expandSingleTonnetz(body, baseOctave, expanded, errOut))
				{
					return false;
				}
				result.append(expanded);
				pos = j;
			}
			else
			{
				result.append(input[pos]);
				++pos;
			}
		}
		output = result;
		return true;
	}

	template <size_t MaxNodes>
	static bool compileTree(
		const QString& text, bool scalarOnly, CompiledPatternTree<MaxNodes>& outTree, QString* errOut,
		const QHash<QString, int>* customMnemonics = nullptr)
	{
		outTree = CompiledPatternTree<MaxNodes>{};
		const QString trimmed = text.trimmed();
		if (trimmed.isEmpty())
		{
			outTree.valid = true;
			outTree.empty = true;
			outTree.cyclePasses = 1;
			return true;
		}

		Parser<MaxNodes> parser{QStringView{trimmed}, 0, scalarOnly, outTree, errOut, customMnemonics};
		const int16_t root = parser.parseGroup(PatternNodeKind::Seq, QLatin1Char('\0'));
		if (root < 0)
		{
			outTree.valid = false;
			outTree.empty = true;
			return false;
		}

		outTree.rootIdx = root;
		const PatternNode& rn = outTree.nodes[static_cast<size_t>(root)];
		if (rn.kind == PatternNodeKind::Stack)
		{
			outTree.layerCount = std::max<uint16_t>(1, rn.childCount);
			uint16_t maxSteps = 0;
			for (int16_t c = rn.firstChild; c >= 0; c = outTree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				maxSteps = std::max(maxSteps, outTree.nodes[static_cast<size_t>(c)].childCount);
			}
			outTree.topStepCount = maxSteps;
		}
		else
		{
			outTree.layerCount = 1;
			outTree.topStepCount = rn.childCount;
		}
		outTree.empty = (outTree.topStepCount == 0);
		outTree.cyclePasses = outTree.empty ? 1 : assignAltStrides(outTree, root, 1);
		outTree.valid = true;
		return true;
	}

	static bool compileFull(
		const MidiFxDeviceConfig& cfg, CompiledMidiPattern& outPat, QString* errOut,
		const QHash<QString, int>* customMnemonics = nullptr)
	{
		outPat = CompiledMidiPattern{};
		QString err;
		QString expandedNotes;
		if (!expandTonnetzExpressions(cfg.patternNotes, cfg.patternBaseOctave, expandedNotes, &err))
		{
			if (errOut) { *errOut = tr("Notes: %1").arg(err); }
			return false;
		}
		if (!compileTree(expandedNotes, false, outPat.notes, &err, customMnemonics))
		{
			if (errOut) { *errOut = tr("Notes: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternDur, true, outPat.dur, &err))
		{
			if (errOut) { *errOut = tr("Dur: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternOct, true, outPat.oct, &err))
		{
			if (errOut) { *errOut = tr("Oct: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternVel, true, outPat.vel, &err))
		{
			if (errOut) { *errOut = tr("Vel: %1").arg(err); }
			return false;
		}
		outPat.valid = true;
		return true;
	}

	// ------------------------------------------------------------------------
	// Real-Time Zero-Allocation Evaluation Helpers
	// ------------------------------------------------------------------------

	template <size_t MaxNodes>
	static int16_t nthChild(const CompiledPatternTree<MaxNodes>& tree, const PatternNode& parent, uint16_t idx) noexcept
	{
		int16_t c = parent.firstChild;
		for (uint16_t i = 0; i < idx && c >= 0; ++i)
		{
			c = tree.nodes[static_cast<size_t>(c)].nextSibling;
		}
		return c;
	}

	template <size_t MaxNodes>
	static void collectScalarNode(
		const CompiledPatternTree<MaxNodes>& tree, int16_t idx, int64_t pass,
		float* outVals, size_t& outCount, size_t maxOut) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || outCount >= maxOut) { return; }
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t reps = std::max<uint8_t>(1, n.repeatCount);
		for (uint8_t r = 0; r < reps && outCount < maxOut; ++r)
		{
			if (n.kind == PatternNodeKind::Atom)
			{
				outVals[outCount++] = n.value;
			}
			else if (n.kind == PatternNodeKind::Alt && n.childCount > 0)
			{
				const int64_t stride = std::max<int64_t>(1, n.altStride);
				const uint16_t pick = static_cast<uint16_t>(((pass / stride) % n.childCount + n.childCount) % n.childCount);
				const int16_t chosen = nthChild(tree, n, pick);
				collectScalarNode(tree, chosen, pass, outVals, outCount, maxOut);
			}
			else if (n.kind == PatternNodeKind::Seq)
			{
				for (int16_t c = n.firstChild; c >= 0 && outCount < maxOut; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
				{
					collectScalarNode(tree, c, pass, outVals, outCount, maxOut);
				}
			}
		}
	}

	template <size_t MaxNodes>
	static size_t evaluateScalarPass(
		const CompiledPatternTree<MaxNodes>& tree, int64_t pass,
		std::array<float, 64>& outVals, float fallback) noexcept
	{
		size_t count = 0;
		if (tree.valid && !tree.empty && tree.rootIdx >= 0)
		{
			collectScalarNode(tree, tree.rootIdx, std::max<int64_t>(0, pass), outVals.data(), count, outVals.size());
		}
		if (count == 0)
		{
			outVals[0] = fallback;
			return 1;
		}
		return count;
	}

	static bool isCycleRate(int rateMode) noexcept
	{
		return rateMode >= 5;
	}

	static double baseStepOrCycleTicks(int rateMode) noexcept
	{
		const double bar = static_cast<double>(DefaultTicksPerBar);
		switch (rateMode)
		{
			case 0: return bar / 16.0; // 1/16 (12 ticks)
			case 1: return bar / 8.0;  // 1/8  (24 ticks)
			case 2: return bar / 12.0; // 1/8T (16 ticks)
			case 3: return bar / 4.0;  // 1/4  (48 ticks)
			case 4: return bar / 32.0; // 1/32 (6 ticks)
			case 5: return bar;        // 1 Bar cycle (192 ticks)
			case 6: return bar * 2.0;  // 2 Bars cycle (384 ticks)
			case 7: return bar * 0.5;  // 1/2 Bar cycle (96 ticks)
			case 8: return bar * 4.0;  // 4 Bars cycle (768 ticks)
			default: return bar / 8.0;
		}
	}

	struct ChordVoiceSpec
	{
		float value = 0.0f;
		bool isLiteralMidi = false;
		bool literalHasOctave = false;
		uint8_t velPct = 100;
		uint8_t probPct = 100;
		int8_t octaveShift = 0;
	};

	struct FlatNoteEvent
	{
		enum class Kind : uint8_t { Note = 0, Rest = 1, Tie = 2 };
		Kind kind = Kind::Rest;
		double startTick = 0.0;
		double endTick = 0.0;
		uint8_t voiceCount = 0;
		std::array<ChordVoiceSpec, 6> voices{};
	};

	static constexpr size_t kMaxFlatPassEvents = 128;

	static void collectChordVoices(
		const CompiledPatternTree<kMaxPatternNodes>& tree, int16_t idx, int64_t pass,
		FlatNoteEvent& ev, uint8_t inheritedProbPct = 100, int8_t inheritedOctShift = 0) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || ev.voiceCount >= ev.voices.size()) { return; }
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t effProb = static_cast<uint8_t>((static_cast<int>(inheritedProbPct) * static_cast<int>(n.probPct)) / 100);
		const int8_t effOct = static_cast<int8_t>(std::clamp(static_cast<int>(inheritedOctShift) + static_cast<int>(n.octaveShift), -4, 4));
		if (n.kind == PatternNodeKind::Atom)
		{
			ev.voices[ev.voiceCount++] = ChordVoiceSpec{
				n.value, n.isLiteralMidi, n.literalHasOctave, n.atomVelPct, effProb, effOct};
		}
		else if (n.kind == PatternNodeKind::Alt && n.childCount > 0)
		{
			const int64_t stride = std::max<int64_t>(1, n.altStride);
			const uint16_t pick = static_cast<uint16_t>(((pass / stride) % n.childCount + n.childCount) % n.childCount);
			collectChordVoices(tree, nthChild(tree, n, pick), pass, ev, effProb, effOct);
		}
		else if (n.kind == PatternNodeKind::Chord || n.kind == PatternNodeKind::Seq || n.kind == PatternNodeKind::Stack)
		{
			for (int16_t c = n.firstChild; c >= 0 && ev.voiceCount < ev.voices.size();
				c = tree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				collectChordVoices(tree, c, pass, ev, effProb, effOct);
			}
		}
	}

	static void pushOrMergeFlatEvent(
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& out, size_t& count,
		const FlatNoteEvent& ev, size_t tieFloorIdx) noexcept
	{
		if (ev.endTick <= ev.startTick + 1e-7) { return; }
		if (ev.kind == FlatNoteEvent::Kind::Tie && count > tieFloorIdx)
		{
			FlatNoteEvent& prev = out[count - 1];
			if (prev.kind == FlatNoteEvent::Kind::Note && std::abs(prev.endTick - ev.startTick) < 1e-4)
			{
				prev.endTick = ev.endTick;
				return;
			}
		}
		if (count < out.size())
		{
			out[count++] = ev;
		}
	}

	static void flattenNode(
		const CompiledPatternTree<kMaxPatternNodes>& tree, int16_t idx, int64_t pass,
		double spanStart, double spanEnd,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& out, size_t& outCount,
		size_t tieFloorIdx, uint8_t inheritedProbPct = 100, int8_t inheritedOctShift = 0) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || spanEnd <= spanStart + 1e-7 || outCount >= out.size())
		{
			return;
		}
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t effProb = static_cast<uint8_t>((static_cast<int>(inheritedProbPct) * static_cast<int>(n.probPct)) / 100);
		const int8_t effOct = static_cast<int8_t>(std::clamp(static_cast<int>(inheritedOctShift) + static_cast<int>(n.octaveShift), -4, 4));
		const uint8_t slow = std::max<uint8_t>(1, n.slowDiv);
		const uint8_t reps = std::max<uint8_t>(1, n.repeatCount);
		const double repDur = (spanEnd - spanStart) / static_cast<double>(reps);

		for (uint8_t r = 0; r < reps && outCount < out.size(); ++r)
		{
			const double s0 = spanStart + repDur * static_cast<double>(r);
			const double s1 = (r + 1 == reps) ? spanEnd : (spanStart + repDur * static_cast<double>(r + 1));

			// For Atom / Chord / Euclid / Stack with /N slow: trigger only on slice 0 of every N cycles
			if (slow > 1 && n.kind != PatternNodeKind::Alt && n.kind != PatternNodeKind::Seq)
			{
				const int64_t stride = std::max<int64_t>(1, n.altStride);
				const int64_t slowPhase = ((pass / stride) % slow + slow) % slow;
				if (slowPhase != 0)
				{
					FlatNoteEvent restEv;
					restEv.kind = FlatNoteEvent::Kind::Rest;
					restEv.startTick = s0;
					restEv.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, restEv, tieFloorIdx);
					continue;
				}
			}

			switch (n.kind)
			{
				case PatternNodeKind::Atom:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Note;
					ev.startTick = s0;
					ev.endTick = s1;
					ev.voiceCount = 1;
					ev.voices[0] = ChordVoiceSpec{
						n.value, n.isLiteralMidi, n.literalHasOctave, n.atomVelPct, effProb, effOct};
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Rest:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Rest;
					ev.startTick = s0;
					ev.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Tie:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Tie;
					ev.startTick = s0;
					ev.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Chord:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Note;
					ev.startTick = s0;
					ev.endTick = s1;
					collectChordVoices(tree, idx, pass, ev, inheritedProbPct, inheritedOctShift);
					if (ev.voiceCount == 0) { ev.kind = FlatNoteEvent::Kind::Rest; }
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Alt:
				{
					if (n.childCount > 0)
					{
						const int64_t stride = std::max<int64_t>(1, n.altStride);
						const uint16_t pick = static_cast<uint16_t>(
							((pass / stride) % n.childCount + n.childCount) % n.childCount);
						flattenNode(tree, nthChild(tree, n, pick), pass, s0, s1, out, outCount, tieFloorIdx, effProb, effOct);
					}
					break;
				}
				case PatternNodeKind::Euclid:
				{
					const int steps = std::max<int>(1, n.euclidSteps);
					const int pulses = std::clamp<int>(n.euclidPulses, 0, steps);
					const int rot = static_cast<int>(n.euclidRot);
					const double stepLen = (s1 - s0) / static_cast<double>(steps);
					for (int step = 0; step < steps && outCount < out.size(); ++step)
					{
						const double es0 = s0 + stepLen * static_cast<double>(step);
						const double es1 = (step + 1 == steps) ? s1 : (s0 + stepLen * static_cast<double>(step + 1));
						const int shifted = (((step - rot) % steps) + steps) % steps;
						const bool hit = pulses > 0 && (((shifted * pulses) % steps) < pulses);
						if (hit && n.firstChild >= 0)
						{
							flattenNode(tree, n.firstChild, pass, es0, es1, out, outCount, tieFloorIdx, effProb, effOct);
						}
						else
						{
							FlatNoteEvent restEv;
							restEv.kind = FlatNoteEvent::Kind::Rest;
							restEv.startTick = es0;
							restEv.endTick = es1;
							pushOrMergeFlatEvent(out, outCount, restEv, tieFloorIdx);
						}
					}
					break;
				}
				case PatternNodeKind::Seq:
				{
					double weightSum = 0.0;
					for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
					{
						weightSum += std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight));
					}
					if (weightSum <= 0.0) { break; }

					// If /N slow is applied to a Seq group (e.g. `[0 2 4 7]/2`), slice weightSum across N cycles
					const double sliceDur = weightSum / static_cast<double>(slow);
					const int64_t stride = std::max<int64_t>(1, n.altStride);
					const int64_t sliceIdx = (slow > 1) ? (((pass / stride) % slow + slow) % slow) : 0;
					const double winW0 = static_cast<double>(sliceIdx) * sliceDur;
					const double winW1 = (sliceIdx + 1 == slow) ? weightSum : (winW0 + sliceDur);

					double acc = 0.0;
					for (int16_t c = n.firstChild; c >= 0 && outCount < out.size();)
					{
						const int16_t nextC = tree.nodes[static_cast<size_t>(c)].nextSibling;
						const double w = std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight));
						const double cW0 = acc;
						acc += w;
						const double cW1 = acc;
						if (cW1 > winW0 + 1e-7 && cW0 < winW1 - 1e-7)
						{
							const double ov0 = std::max(cW0, winW0);
							const double ov1 = std::min(cW1, winW1);
							const double cs0 = s0 + (s1 - s0) * ((ov0 - winW0) / sliceDur);
							const double cs1 = (ov1 >= winW1 - 1e-7) ? s1 : (s0 + (s1 - s0) * ((ov1 - winW0) / sliceDur));
							flattenNode(tree, c, pass, cs0, cs1, out, outCount, tieFloorIdx, effProb, effOct);
						}
						c = nextC;
					}
					break;
				}
				case PatternNodeKind::Stack:
				{
					for (int16_t c = n.firstChild; c >= 0 && outCount < out.size();
						c = tree.nodes[static_cast<size_t>(c)].nextSibling)
					{
						const size_t layerFloor = outCount;
						flattenNode(tree, c, pass, s0, s1, out, outCount, layerFloor, effProb, effOct);
					}
					break;
				}
			}
		}
	}

	static double computeSeqLayerWeights(
		const CompiledPatternTree<kMaxPatternNodes>& tree, const PatternNode& seqNode,
		const std::array<float, 64>& durVals, size_t durCount,
		std::array<double, 128>& outSlotWeights, size_t& outSlotCount) noexcept
	{
		outSlotCount = 0;
		double weightSum = 0.0;
		for (int16_t c = seqNode.firstChild; c >= 0 && outSlotCount < outSlotWeights.size();
			c = tree.nodes[static_cast<size_t>(c)].nextSibling)
		{
			const double dMult = std::clamp(static_cast<double>(durVals[outSlotCount % durCount]), 0.0625, 32.0);
			const double w = std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight)) * dMult;
			outSlotWeights[outSlotCount++] = w;
			weightSum += w;
		}
		return weightSum;
	}

	static void flattenTopSeqLayer(
		const CompiledPatternTree<kMaxPatternNodes>& tree, const PatternNode& seqNode,
		int64_t pass, double passStartTick, double passTicks, double layerNaturalTicks,
		const std::array<double, 128>& slotWeights, size_t slotCount, double weightSum,
		bool cycleMode,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& outEvents, size_t& outCount) noexcept
	{
		if (slotCount == 0 || weightSum <= 0.0 || outCount >= outEvents.size()) { return; }
		const size_t layerFloor = outCount;
		const double singleSpan = cycleMode ? passTicks : std::max(1.0, layerNaturalTicks);

		double tileOffset = 0.0;
		int tileGuard = 0;
		while (tileOffset < passTicks - 1e-5 && outCount < outEvents.size() && tileGuard++ < 32)
		{
			double acc = 0.0;
			size_t slotIdx = 0;
			for (int16_t c = seqNode.firstChild; c >= 0 && slotIdx < slotCount && outCount < outEvents.size();
				c = tree.nodes[static_cast<size_t>(c)].nextSibling, ++slotIdx)
			{
				const double rel0 = tileOffset + singleSpan * (acc / weightSum);
				acc += slotWeights[slotIdx];
				const double rel1 = (slotIdx + 1 == slotCount)
					? (tileOffset + singleSpan)
					: (tileOffset + singleSpan * (acc / weightSum));
				if (rel0 >= passTicks - 1e-5) { break; }
				const double clampedRel1 = std::min(passTicks, rel1);
				flattenNode(tree, c, pass, passStartTick + rel0, passStartTick + clampedRel1, outEvents, outCount, layerFloor);
			}
			if (cycleMode) { break; }
			tileOffset += singleSpan;
		}
	}

	static double flattenPass(
		const CompiledMidiPattern& pat, int rateMode, int64_t pass, double passStartTick,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& outEvents, size_t& outCount, uint64_t& outNoteSteps) noexcept
	{
		outCount = 0;
		outNoteSteps = 0;
		if (!pat.valid || pat.notes.empty || pat.notes.rootIdx < 0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		std::array<float, 64> durVals{};
		const size_t durCount = evaluateScalarPass(pat.dur, pass, durVals, 1.0f);

		const auto& tree = pat.notes;
		const PatternNode& root = tree.nodes[static_cast<size_t>(tree.rootIdx)];
		if (root.childCount == 0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		const bool cycleMode = isCycleRate(rateMode);
		const double baseUnit = baseStepOrCycleTicks(rateMode);

		if (root.kind == PatternNodeKind::Stack)
		{
			double passTicks = cycleMode ? std::max(1.0, baseUnit) : 0.0;
			if (!cycleMode)
			{
				for (int16_t layerIdx = root.firstChild; layerIdx >= 0;
					layerIdx = tree.nodes[static_cast<size_t>(layerIdx)].nextSibling)
				{
					std::array<double, 128> sw{};
					size_t sc = 0;
					const double wSum = computeSeqLayerWeights(
						tree, tree.nodes[static_cast<size_t>(layerIdx)], durVals, durCount, sw, sc);
					if (sc > 0 && wSum > 0.0)
					{
						passTicks = std::max(passTicks, wSum * baseUnit);
					}
				}
				if (passTicks <= 0.0) { passTicks = static_cast<double>(DefaultTicksPerBar); }
			}

			for (int16_t layerIdx = root.firstChild; layerIdx >= 0 && outCount < outEvents.size();
				layerIdx = tree.nodes[static_cast<size_t>(layerIdx)].nextSibling)
			{
				const PatternNode& layerNode = tree.nodes[static_cast<size_t>(layerIdx)];
				std::array<double, 128> sw{};
				size_t sc = 0;
				const double wSum = computeSeqLayerWeights(tree, layerNode, durVals, durCount, sw, sc);
				if (sc > 0 && wSum > 0.0)
				{
					flattenTopSeqLayer(
						tree, layerNode, pass, passStartTick, passTicks,
						wSum * baseUnit, sw, sc, wSum, cycleMode, outEvents, outCount);
				}
			}

			// Sort parallel layer events chronologically by startTick (insertion sort — zero allocation!)
			for (size_t i = 1; i < outCount; ++i)
			{
				const FlatNoteEvent keyEv = outEvents[i];
				size_t j = i;
				while (j > 0 && outEvents[j - 1].startTick > keyEv.startTick + 1e-7)
				{
					outEvents[j] = outEvents[j - 1];
					--j;
				}
				outEvents[j] = keyEv;
			}

			for (size_t i = 0; i < outCount; ++i)
			{
				if (outEvents[i].kind == FlatNoteEvent::Kind::Note) { ++outNoteSteps; }
			}
			return passTicks;
		}

		std::array<double, 128> slotWeights{};
		size_t slotCount = 0;
		const double weightSum = computeSeqLayerWeights(tree, root, durVals, durCount, slotWeights, slotCount);
		if (slotCount == 0 || weightSum <= 0.0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		const double passTicks = cycleMode
			? std::max(1.0, baseUnit)
			: std::max(1.0, weightSum * baseUnit);

		flattenTopSeqLayer(
			tree, root, pass, passStartTick, passTicks,
			weightSum * baseUnit, slotWeights, slotCount, weightSum, cycleMode, outEvents, outCount);

		for (size_t i = 0; i < outCount; ++i)
		{
			if (outEvents[i].kind == FlatNoteEvent::Kind::Note)
			{
				++outNoteSteps;
			}
		}
		return passTicks;
	}

	static double snapNearInt(double v) noexcept
	{
		const double r = std::round(v);
		return (std::abs(v - r) < 1e-7) ? r : v;
	}

	static int resolveVoiceMidiKey(
		const ChordVoiceSpec& voice, int anchorKey, int octOffset,
		int effectiveRoot, int effectiveScale, int baseOctave) noexcept
	{
		const int totalOct = std::clamp(octOffset + static_cast<int>(voice.octaveShift), -6, 6);
		if (voice.isLiteralMidi)
		{
			if (voice.literalHasOctave)
			{
				return std::clamp(static_cast<int>(std::lround(voice.value)) + totalOct * 12, 0, NumKeys - 1);
			}
			const int pc = std::clamp(static_cast<int>(std::lround(voice.value)), 0, 11);
			const int anchorShift = anchorKey - ((baseOctave + 1) * 12 + effectiveRoot);
			return std::clamp((baseOctave + 1 + totalOct) * 12 + pc + anchorShift, 0, NumKeys - 1);
		}

		const double deg = static_cast<double>(voice.value);
		if (effectiveScale >= kNumScales) // Chromatic (12-st)
		{
			return std::clamp(anchorKey + totalOct * 12 + static_cast<int>(std::lround(deg)), 0, NumKeys - 1);
		}

		const int intDeg = static_cast<int>(std::floor(deg + 1e-6));
		const int chromaAlter = static_cast<int>(std::lround((deg - static_cast<double>(intDeg)) * 2.0));
		const int shiftedAnchor = std::clamp(anchorKey + totalOct * 12, 0, NumKeys - 1);
		return std::clamp(stepKeyDiatonic(shiftedAnchor, effectiveRoot, effectiveScale, intDeg) + chromaAlter, 0, NumKeys - 1);
	}
};

MidiFxChain::PatternDiagnostics MidiFxChain::validatePatternConfig(
	const MidiFxDeviceConfig& cfg, const QHash<QString, int>* customMnemonics)
{
	PatternDiagnostics diag;
	CompiledMidiPattern compiled{};
	QString err;
	if (!PatternEngine::compileFull(cfg, compiled, &err, customMnemonics))
	{
		diag.valid = false;
		diag.error = err;
		diag.summary = err;
		return diag;
	}

	diag.valid = true;
	diag.topSteps = static_cast<int>(compiled.notes.topStepCount);
	diag.layerCount = static_cast<int>(std::max<uint16_t>(1, compiled.notes.layerCount));
	uint16_t passes = std::max<uint16_t>(1, compiled.notes.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.dur.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.oct.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.vel.cyclePasses);
	diag.cyclePasses = static_cast<int>(passes);

	if (compiled.notes.empty)
	{
		diag.summary = tr("Empty pattern (silent)");
	}
	else if (diag.layerCount > 1 && diag.cyclePasses > 1)
	{
		diag.summary = tr("%1 layers · %2-pass cycle").arg(diag.layerCount).arg(diag.cyclePasses);
	}
	else if (diag.layerCount > 1)
	{
		diag.summary = tr("%1 parallel layers").arg(diag.layerCount);
	}
	else if (diag.cyclePasses > 1)
	{
		diag.summary = tr("%1 step(s)/pass · %2-pass cycle").arg(diag.topSteps).arg(diag.cyclePasses);
	}
	else
	{
		diag.summary = tr("%1 step(s)/pass").arg(diag.topSteps);
	}
	return diag;
}

bool MidiFxChain::compilePatternForClip(
	const MidiFxDeviceConfig& cfg, CompiledMidiPattern& outPat, QString* errOut,
	const QHash<QString, int>* customMnemonics)
{
	return PatternEngine::compileFull(sanitizeConfig(cfg), outPat, errOut, customMnemonics);
}

tick_t MidiFxChain::computePatternLoopTicks(const CompiledMidiPattern& pat, int rateMode)
{
	if (!pat.valid || pat.notes.empty)
	{
		return static_cast<tick_t>( std::max(1.0, std::round(PatternEngine::isCycleRate(rateMode)
			? PatternEngine::baseStepOrCycleTicks(rateMode)
			: static_cast<double>(DefaultTicksPerBar))) );
	}
	std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flat{};
	size_t count = 0;
	uint64_t noteSteps = 0;
	const double ticks = PatternEngine::flattenPass(pat, std::clamp(rateMode, 0, 8), 0, 0.0, flat, count, noteSteps);
	return std::max<tick_t>(1, static_cast<tick_t>(std::llround(ticks)));
}

std::vector<MidiFxChain::PreviewHit> MidiFxChain::previewPatternPassHits(
	const MidiFxDeviceConfig& rawCfg, int passIndex, const QHash<QString, int>* customMnemonics)
{
	std::vector<PreviewHit> hits;
	const MidiFxDeviceConfig cfg = sanitizeConfig(rawCfg);
	CompiledMidiPattern pat{};
	if (!PatternEngine::compileFull(cfg, pat, nullptr, customMnemonics) || !pat.valid || pat.notes.empty)
	{
		return hits;
	}

	std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flat{};
	size_t count = 0;
	uint64_t noteSteps = 0;
	const double passLen = std::max(1.0, PatternEngine::flattenPass(
		pat, cfg.patternRate, std::max(0, passIndex), 0.0, flat, count, noteSteps));

	std::array<float, 64> octVals{};
	std::array<float, 64> velVals{};
	const size_t octCount = PatternEngine::evaluateScalarPass(pat.oct, std::max(0, passIndex), octVals, 0.0f);
	const size_t velCount = PatternEngine::evaluateScalarPass(pat.vel, std::max(0, passIndex), velVals, 100.0f);

	const int effRoot = cfg.patternRoot;
	const int effScale = (cfg.patternScale == 0) ? 1 : (cfg.patternScale <= kNumScales ? cfg.patternScale - 1 : kNumScales);
	const int anchorKey = std::clamp((cfg.patternBaseOctave + 1) * 12 + effRoot, 0, NumKeys - 1);
	const double gateFrac = std::clamp(static_cast<double>(cfg.patternGate) / 100.0, 0.1, 1.0);

	uint64_t ord = 0;
	for (size_t i = 0; i < count; ++i)
	{
		const auto& fev = flat[i];
		if (fev.kind != PatternEngine::FlatNoteEvent::Kind::Note || fev.voiceCount == 0) { continue; }
		const int octOff = std::clamp(static_cast<int>(std::lround(octVals[static_cast<size_t>(ord % octCount)])), -4, 4);
		const double baseVel = static_cast<double>(velVals[static_cast<size_t>(ord % velCount)]);
		++ord;

		const float s01 = std::clamp(static_cast<float>(fev.startTick / passLen), 0.0f, 1.0f);
		const float dur01 = static_cast<float>(((fev.endTick - fev.startTick) * gateFrac) / passLen);
		const float e01 = std::clamp(s01 + std::max(0.01f, dur01), s01 + 0.01f, 1.0f);

		for (uint8_t v = 0; v < fev.voiceCount; ++v)
		{
			PreviewHit h;
			h.start01 = s01;
			h.end01 = e01;
			h.midiKey = PatternEngine::resolveVoiceMidiKey(
				fev.voices[v], anchorKey, octOff, effRoot, effScale, cfg.patternBaseOctave);
			h.velocity = std::clamp(
				static_cast<int>(std::lround(baseVel * (static_cast<double>(fev.voices[v].velPct) / 100.0))),
				1, static_cast<int>(MaxVolume));
			hits.push_back(h);
		}
	}
	return hits;
}

std::vector<Note> MidiFxChain::bakeStandaloneCodeConfig(
	const MidiFxDeviceConfig& rawCfg, tick_t clipLengthTicks, double bpm, double sampleRate,
	const QHash<QString, int>* customMnemonics)
{
	MidiFxChain temp;
	MidiFxDeviceConfig cfg = sanitizeConfig(rawCfg);
	cfg.type = MidiFxType::Pattern;
	cfg.enabled = true;
	cfg.condMode = 0;
	temp.addDevice(cfg);
	if (customMnemonics && !customMnemonics->isEmpty())
	{
		std::lock_guard<std::mutex> lock(temp.m_rtMutex);
		if (temp.m_rtDeviceCount > 0)
		{
			PatternEngine::compileFull(cfg, temp.m_rtDevices[0].compiledPattern, nullptr, customMnemonics);
		}
	}

	MidiFxBakeOptions opts;
	opts.bpm = bpm;
	opts.sampleRate = sampleRate;
	opts.clipLengthTicks = std::max<tick_t>(1, clipLengthTicks);
	opts.maxTailTicks = 0;
	NoteVector emptyNotes;
	return temp.bakeNotes(emptyNotes, opts);
}

MidiFxChain::PatternLiveStatus MidiFxChain::patternLiveStatus(size_t deviceIndex) const
{
	PatternLiveStatus st;
	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock() || deviceIndex >= m_rtDeviceCount)
	{
		return st;
	}
	const DeviceRuntime& dev = m_rtDevices[deviceIndex];
	if (dev.config.type != MidiFxType::Pattern || !dev.config.enabled)
	{
		return st;
	}
	const bool recent = (m_rtFrameCursor - dev.patLastActiveBlockFrame) < 24000;
	st.active = recent && dev.patLastEmittedKey >= 0;
	st.passIndex = dev.patLastEmittedPass;
	st.lastKey = dev.patLastEmittedKey;
	return st;
}

MidiFxChain::PatternLiveStatus MidiFxChain::clipCodeLiveStatus() const
{
	PatternLiveStatus st;
	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock())
	{
		return st;
	}
	const int64_t lastFrame = std::max(
		m_clipCodeRuntime.patLastSpanBlockFrame,
		m_clipCodeRuntime.patLastActiveBlockFrame);
	const bool recent = (m_rtFrameCursor - lastFrame) < 24000;
	st.active = recent && m_clipCodeRuntime.patLastEmittedKey >= 0;
	st.passIndex = m_clipCodeRuntime.patLastEmittedPass;
	st.lastKey = m_clipCodeRuntime.patLastEmittedKey;
	return st;
}


// ============================================================================
// Device 8: Live Pattern (FoxDot / Tidal / Strudel Mini-Notation)
// ============================================================================

void MidiFxChain::processPattern(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar, ScaleContext& scaleCtx,
	const ClipTickSpan* clipSpans, size_t clipSpanCount)
{
	// 1. Resolve scale context and propagate downstream (so NoteEcho / ChordStrum inherit Live Pattern's scale)
	int effectiveRoot = dev.config.patternRoot;
	int effectiveScale = 1; // Natural Minor fallback
	if (dev.config.patternScale == 0) // Upstream Scale Lock
	{
		if (scaleCtx.active)
		{
			effectiveRoot = scaleCtx.root;
			effectiveScale = scaleCtx.scaleType;
		}
		else
		{
			effectiveRoot = dev.config.patternRoot;
			effectiveScale = 1;
		}
	}
	else if (dev.config.patternScale <= kNumScales)
	{
		effectiveScale = dev.config.patternScale - 1;
	}
	else
	{
		effectiveScale = kNumScales; // Chromatic (12-st)
	}

	if (effectiveScale < kNumScales)
	{
		scaleCtx.active = true;
		scaleCtx.root = effectiveRoot;
		scaleCtx.scaleType = effectiveScale;
	}

	const int inputMode = dev.config.patternInputMode; // 0=Auto(Transpose), 1=FixedRoot, 2=Layer(Thru)

	auto handleInputEvent = [&](const MidiFxEvent& ev) noexcept {
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			HeldArpNote* target = nullptr;
			for (auto& h : dev.heldNotes)
			{
				if (h.active && ((ev.tag != 0 && h.tag == ev.tag) || (ev.tag == 0 && h.key == ev.key)))
				{
					target = &h;
					break;
				}
			}
			if (!target)
			{
				for (auto& h : dev.heldNotes)
				{
					if (!h.active)
					{
						target = &h;
						break;
					}
				}
			}
			if (target)
			{
				target->active = true;
				target->tag = ev.tag;
				target->key = ev.key;
				target->volume = ev.volume;
				target->panning = ev.panning;
				target->order = ++dev.heldOrderCounter;
			}

			if (inputMode == 2) // Layer (Thru)
			{
				MidiFxEvent thru = ev;
				thru.tag = dev.nextOutTag++;
				for (auto& m : dev.mappings)
				{
					if (!m.active)
					{
						m.active = true;
						m.inTag = ev.tag;
						m.inKey = ev.key;
						m.count = 1;
						m.outKeys[0] = thru.key;
						m.outTags[0] = thru.tag;
						break;
					}
				}
				pushOutEvent(outBuf, outCount, outCap, thru);
			}
		}
		else
		{
			for (auto& h : dev.heldNotes)
			{
				if (h.active && ((ev.tag != 0 && h.tag == ev.tag) || (ev.tag == 0 && h.key == ev.key)))
				{
					h.active = false;
				}
			}

			if (inputMode == 2) // Layer (Thru)
			{
				for (auto& m : dev.mappings)
				{
					if (m.active && ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key)))
					{
						MidiFxEvent offEv = ev;
						offEv.key = m.outKeys[0];
						offEv.tag = m.outTags[0];
						pushOutEvent(outBuf, outCount, outCap, offEv);
						m.active = false;
						break;
					}
				}
			}
		}
	};

	auto latestHeldNote = [&](int& outKey, int& outVol, int& outPan) noexcept -> bool {
		uint64_t bestOrder = 0;
		const HeldArpNote* best = nullptr;
		for (const auto& h : dev.heldNotes)
		{
			if (h.active && (!best || h.order >= bestOrder))
			{
				best = &h;
				bestOrder = h.order;
			}
		}
		if (!best) { return false; }
		outKey = best->key;
		outVol = best->volume;
		outPan = best->panning;
		return true;
	};

	const CompiledMidiPattern& pat = dev.compiledPattern;
	const bool canGenerate = pat.valid && !pat.notes.empty && pat.notes.rootIdx >= 0;
	const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
	const double nominalFramesPerTick = std::max(1.0, (sampleRate * 60.0 / bpm) / ticksPerBeat);

	auto evaluateTickWindow = [&](
		double winStartTick, double winEndTick, double maxRemainingTicks,
		int64_t winStartAbsFrame, double fpt, int barForCond) noexcept {
		if (!canGenerate || winEndTick <= winStartTick) { return; }

		if (winStartTick < dev.patCursorPassStartTick - 1e-6)
		{
			dev.patCursorPass = 0;
			dev.patCursorPassStartTick = 0.0;
			dev.patCursorNoteOrdinal = 0;
		}

		std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flatEvents{};
		size_t flatCount = 0;
		uint64_t passNoteSteps = 0;

		// Fast-forward cursor to the pass containing winStartTick
		int guard = 0;
		while (guard++ < 512)
		{
			const double passLen = PatternEngine::flattenPass(
				pat, dev.config.patternRate, dev.patCursorPass, dev.patCursorPassStartTick,
				flatEvents, flatCount, passNoteSteps);
			if (dev.patCursorPassStartTick + passLen > winStartTick + 1e-7)
			{
				break;
			}
			dev.patCursorPassStartTick += passLen;
			dev.patCursorNoteOrdinal += passNoteSteps;
			++dev.patCursorPass;
		}

		int heldKey = -1;
		int heldVol = DefaultVolume;
		int heldPan = DefaultPanning;
		const bool hasHeld = (inputMode == 0) && latestHeldNote(heldKey, heldVol, heldPan);
		const int defaultAnchor = (dev.config.patternBaseOctave + 1) * 12 + effectiveRoot;
		const int anchorKey = hasHeld
			? std::clamp(heldKey + (dev.config.patternBaseOctave - 4) * 12, 0, NumKeys - 1)
			: std::clamp(defaultAnchor, 0, NumKeys - 1);
		const double velInputScale = hasHeld
			? (static_cast<double>(heldVol) / static_cast<double>(DefaultVolume))
			: 1.0;

		// Inspect current pass (and next pass if winEndTick crosses a pass boundary)
		int64_t inspectPass = dev.patCursorPass;
		double inspectPassStart = dev.patCursorPassStartTick;
		uint64_t inspectNoteOrdBase = dev.patCursorNoteOrdinal;

		for (int passIter = 0; passIter < 3 && inspectPassStart < winEndTick - 1e-7; ++passIter)
		{
			const double passLen = PatternEngine::flattenPass(
				pat, dev.config.patternRate, inspectPass, inspectPassStart,
				flatEvents, flatCount, passNoteSteps);
			const double passEnd = inspectPassStart + passLen;

			// Cross-pass tie lookahead: if final event is a Note ending at passEnd, check leading Tie in next pass
			if (flatCount > 0)
			{
				auto& lastEv = flatEvents[flatCount - 1];
				if (lastEv.kind == PatternEngine::FlatNoteEvent::Kind::Note
					&& std::abs(lastEv.endTick - passEnd) < 1e-4)
				{
					std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> nextFlat{};
					size_t nextCount = 0;
					uint64_t nextSteps = 0;
					PatternEngine::flattenPass(
						pat, dev.config.patternRate, inspectPass + 1, passEnd,
						nextFlat, nextCount, nextSteps);
					double expectedTieStart = passEnd;
					for (size_t ni = 0; ni < nextCount; ++ni)
					{
						if (nextFlat[ni].kind == PatternEngine::FlatNoteEvent::Kind::Tie
							&& std::abs(nextFlat[ni].startTick - expectedTieStart) < 1e-4)
						{
							lastEv.endTick = nextFlat[ni].endTick;
							expectedTieStart = nextFlat[ni].endTick;
						}
						else
						{
							break;
						}
					}
				}
			}

			std::array<float, 64> octVals{};
			std::array<float, 64> velVals{};
			const size_t octCount = PatternEngine::evaluateScalarPass(pat.oct, inspectPass, octVals, 0.0f);
			const size_t velCount = PatternEngine::evaluateScalarPass(pat.vel, inspectPass, velVals, 100.0f);

			const double swingPct = static_cast<double>(dev.config.patternSwing);
			const double swingGridTicks = PatternEngine::isCycleRate(dev.config.patternRate)
				? (passLen / static_cast<double>(std::max<uint16_t>(1, pat.notes.topStepCount)))
				: PatternEngine::baseStepOrCycleTicks(dev.config.patternRate);

			uint64_t localOrd = 0;
			for (size_t ei = 0; ei < flatCount; ++ei)
			{
				const auto& fev = flatEvents[ei];
				if (fev.kind != PatternEngine::FlatNoteEvent::Kind::Note || fev.voiceCount == 0)
				{
					continue;
				}
				const uint64_t noteOrd = inspectNoteOrdBase + localOrd;
				++localOrd;

				const double snappedStart = PatternEngine::snapNearInt(fev.startTick);
				if (snappedStart < winStartTick || snappedStart >= winEndTick)
				{
					continue;
				}
				// Do not trigger a brand-new note at or beyond the block's remaining boundary
				if (snappedStart - winStartTick >= maxRemainingTicks - 1e-6)
				{
					continue;
				}

				const int eventBar = barForCond >= 0
					? barForCond
					: static_cast<int>(std::max(0.0, std::floor(snappedStart / static_cast<double>(DefaultTicksPerBar))));
				if (!dev.shouldTriggerOnNote(eventBar))
				{
					continue;
				}

				double rawDurTicks = std::max(0.25, fev.endTick - snappedStart);
				double swingOffsetTicks = 0.0;
				if (swingPct > 0.0 && swingGridTicks > 0.5)
				{
					const double gridIdx = snappedStart / swingGridTicks;
					const double nearestInt = std::round(gridIdx);
					if (std::abs(gridIdx - nearestInt) < 1e-3 && (static_cast<int64_t>(nearestInt) & 1LL) == 1LL)
					{
						swingOffsetTicks = (swingPct / 100.0) * (swingGridTicks / 3.0);
					}
				}

				const double subTickOffset = std::max(0.0, (snappedStart - winStartTick) + swingOffsetTicks);
				const double availTicks = std::max(0.1, maxRemainingTicks - subTickOffset);
				const double gatedTicks = std::min(
					availTicks,
					rawDurTicks * (static_cast<double>(dev.config.patternGate) / 100.0));

				const int64_t dueOnFrame = winStartAbsFrame + std::max<int64_t>(0, static_cast<int64_t>(std::llround(subTickOffset * fpt)));
				const int64_t gateFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(gatedTicks * fpt)));
				const int64_t dueOffFrame = dueOnFrame + gateFrames;

				const int octOff = std::clamp(
					static_cast<int>(std::lround(octVals[static_cast<size_t>(noteOrd % octCount)])), -4, 4);
				const double rawVel = static_cast<double>(velVals[static_cast<size_t>(noteOrd % velCount)]) * velInputScale;
				const int finalPan = hasHeld ? heldPan : DefaultPanning;

				dev.patLastOpenTagCount = 0;
				int primaryKey = -1;

				std::array<int, 8> emittedKeys{};
				uint8_t emittedCount = 0;
				for (uint8_t vi = 0; vi < fev.voiceCount; ++vi)
				{
					if (fev.voices[vi].probPct < 100
						&& (dev.nextRand01() * 100.0f) >= static_cast<float>(fev.voices[vi].probPct))
					{
						continue;
					}

					const int midiKey = PatternEngine::resolveVoiceMidiKey(
						fev.voices[vi], anchorKey, octOff,
						effectiveRoot, effectiveScale, dev.config.patternBaseOctave);

					// Deduplicate identical keys inside the same chord
					bool dup = false;
					for (uint8_t pj = 0; pj < emittedCount; ++pj)
					{
						if (emittedKeys[pj] == midiKey)
						{
							dup = true;
							break;
						}
					}
					if (dup) { continue; }
					if (emittedCount < emittedKeys.size())
					{
						emittedKeys[emittedCount++] = midiKey;
					}

					const double voiceVel = rawVel * (static_cast<double>(fev.voices[vi].velPct) / 100.0);
					const int voiceVol = std::clamp(
						static_cast<int>(std::lround(voiceVel)), 1, static_cast<int>(MaxVolume));

					MidiFxEvent onEv;
					onEv.type = MidiFxEvent::Type::NoteOn;
					onEv.key = midiKey;
					onEv.volume = voiceVol;
					onEv.panning = finalPan;
					onEv.frameOffset = 0;
					onEv.lengthFrames = static_cast<f_cnt_t>(gateFrames);
					onEv.tag = dev.nextOutTag++;

					MidiFxEvent offEv = onEv;
					offEv.type = MidiFxEvent::Type::NoteOff;
					offEv.lengthFrames = 0;

					dev.scheduleEvent(dueOnFrame, onEv);
					dev.scheduleEvent(dueOffFrame, offEv);

					if (dev.patLastOpenTagCount < dev.patLastOpenTags.size())
					{
						dev.patLastOpenTags[dev.patLastOpenTagCount++] = onEv.tag;
					}
					if (primaryKey < 0) { primaryKey = midiKey; }
				}

				if (primaryKey >= 0)
				{
					const int cycleMod = std::max<int>(1, static_cast<int>(pat.notes.cyclePasses));
					dev.patLastEmittedPass = static_cast<int>(inspectPass % cycleMod);
					dev.patLastEmittedKey = primaryKey;
					dev.patLastActiveBlockFrame = blockStartFrame;
				}
			}

			inspectPassStart = passEnd;
			inspectNoteOrdBase += passNoteSteps;
			++inspectPass;
		}
	};

	size_t inIdx = 0;

	if (clipSpanCount > 0)
	{
		dev.patLiveAuditionWasHeld = false;

		for (size_t si = 0; si < clipSpanCount; ++si)
		{
			const ClipTickSpan& sp = clipSpans[si];
			while (inIdx < inCount && inBuf[inIdx].frameOffset <= sp.frameOffset)
			{
				handleInputEvent(inBuf[inIdx++]);
			}

			const int64_t spanAbsFrame = blockStartFrame + static_cast<int64_t>(sp.frameOffset);
			const int64_t maxGapFrames = static_cast<int64_t>(sp.framesPerTick) * 6;
			const bool recentSpan = (spanAbsFrame - dev.patLastSpanBlockFrame) <= maxGapFrames;
			const bool sameClip = (sp.clipId == dev.patPrevClipId);

			if (sameClip && recentSpan && sp.clipRelTick == 0 && dev.patPrevClipTick == sp.clipEndTick - 1)
			{
				// Seamless pattern loop wrap -> keep advancing alternating `< >` passes across repeats!
				dev.patLoopOffsetTicks += std::max<int64_t>(1, static_cast<int64_t>(sp.clipEndTick));
			}
			else if (!(sameClip && recentSpan && sp.clipRelTick > dev.patPrevClipTick
				&& (sp.clipRelTick - dev.patPrevClipTick) <= 4))
			{
				// New Song block, playhead seek, or gap between blocks -> start fresh from pass 0 at clipRelTick
				dev.patLoopOffsetTicks = 0;
				dev.patCursorPass = 0;
				dev.patCursorPassStartTick = 0.0;
				dev.patCursorNoteOrdinal = 0;
			}

			dev.patPrevClipTick = sp.clipRelTick;
			dev.patPrevClipId = sp.clipId;
			dev.patLastSpanBlockFrame = spanAbsFrame;

			const double effTick0 = static_cast<double>(dev.patLoopOffsetTicks + static_cast<int64_t>(sp.clipRelTick));
			const double effTick1 = effTick0 + 1.0;
			const double remBlockTicks = static_cast<double>(std::max<tick_t>(1, sp.clipEndTick - sp.clipRelTick));
			const int condBar = (dev.config.condMode == 2)
				? (currentBar >= 0 ? currentBar : static_cast<int>(effTick0 / static_cast<double>(DefaultTicksPerBar)))
				: -1;

			evaluateTickWindow(
				effTick0, effTick1, remBlockTicks,
				spanAbsFrame, static_cast<double>(sp.framesPerTick), condBar);
		}

		while (inIdx < inCount)
		{
			handleInputEvent(inBuf[inIdx++]);
		}
	}
	else
	{
		// No active Song block or Pattern tick span in this audio period:
		// support live MIDI keyboard hold-to-audition when Input == Auto (Transpose)!
		f_cnt_t lastReleaseOffset = 0;
		while (inIdx < inCount)
		{
			if (inBuf[inIdx].type == MidiFxEvent::Type::NoteOff)
			{
				lastReleaseOffset = inBuf[inIdx].frameOffset;
			}
			handleInputEvent(inBuf[inIdx++]);
		}

		const bool transportIdleForSpan = (blockStartFrame - dev.patLastSpanBlockFrame) > static_cast<int64_t>(nominalFramesPerTick * 4.0);
		if (transportIdleForSpan && inputMode == 0)
		{
			int heldKey = -1;
			int heldVol = DefaultVolume;
			int heldPan = DefaultPanning;
			const bool hasHeld = latestHeldNote(heldKey, heldVol, heldPan);
			if (hasHeld)
			{
				if (!dev.patLiveAuditionWasHeld)
				{
					dev.patLiveAuditionWasHeld = true;
					dev.patLiveAuditionTick = 0.0;
					dev.patCursorPass = 0;
					dev.patCursorPassStartTick = 0.0;
					dev.patCursorNoteOrdinal = 0;
				}
				const double blockTicks = static_cast<double>(frames) / nominalFramesPerTick;
				const double t0 = dev.patLiveAuditionTick;
				const double t1 = t0 + blockTicks;
				evaluateTickWindow(t0, t1, 1000000.0, blockStartFrame, nominalFramesPerTick, currentBar);
				dev.patLiveAuditionTick = t1;
			}
			else if (dev.patLiveAuditionWasHeld)
			{
				dev.patLiveAuditionWasHeld = false;
				// Immediately release any notes still sounding from live keyboard audition
				const int64_t blockEnd = blockStartFrame + static_cast<int64_t>(frames);
				for (auto& s : dev.scheduled)
				{
					if (!s.active) { continue; }
					if (s.event.type == MidiFxEvent::Type::NoteOn && s.dueFrame >= blockEnd)
					{
						const uint64_t cancelledTag = s.event.tag;
						s.active = false;
						for (auto& s2 : dev.scheduled)
						{
							if (s2.active && s2.event.tag == cancelledTag) { s2.active = false; }
						}
					}
					else if (s.event.type == MidiFxEvent::Type::NoteOff)
					{
						MidiFxEvent offEv = s.event;
						offEv.frameOffset = std::clamp<f_cnt_t>(lastReleaseOffset, 0, frames - 1);
						pushOutEvent(outBuf, outCount, outCap, offEv);
						s.active = false;
					}
				}
				dev.patLastOpenTagCount = 0;
			}
		}
	}

	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);
}


} // namespace lmms
