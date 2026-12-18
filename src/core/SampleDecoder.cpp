/*
 * SampleDecoder.cpp - Decodes audio files in various formats
 *
 * Copyright (c) 2023 saker <sakertooth@gmail.com>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "SampleDecoder.h"

#include <QFile>
#include <QString>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <sndfile.h>

#ifdef LMMS_HAVE_OGGVORBIS
#include <vorbis/vorbisfile.h>
#endif

#include "AudioEngine.h"
#include "DrumSynth.h"
#include "Engine.h"
#include "LmmsTypes.h"

namespace lmms {

namespace {

using Decoder = std::optional<SampleDecoder::Result> (*)(const QString&);

auto decodeSampleSF(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
auto decodeSampleDS(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
#ifdef LMMS_HAVE_OGGVORBIS
auto decodeSampleOggVorbis(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
#endif

static constexpr std::array<Decoder, 3> decoders = {&decodeSampleSF,
#ifdef LMMS_HAVE_OGGVORBIS
	&decodeSampleOggVorbis,
#endif
	&decodeSampleDS};

auto decodeSampleSF(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	SNDFILE* sndFile = nullptr;
	auto sfInfo = SF_INFO{};

	// TODO: Remove use of QFile
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	sndFile = sf_open_fd(file.handle(), SFM_READ, &sfInfo, false);
	if (!sndFile) { return std::nullopt; }

	auto buf = std::vector<sample_t>(sfInfo.channels * sfInfo.frames);
	sf_read_float(sndFile, buf.data(), buf.size());

	sf_close(sndFile);
	file.close();

	auto result = std::vector<SampleFrame>(sfInfo.frames);
	for (int i = 0; i < static_cast<int>(result.size()); ++i)
	{
		if (sfInfo.channels == 1)
		{
			// Upmix from mono to stereo
			result[i] = {buf[i], buf[i]};
		}
		else if (sfInfo.channels > 1)
		{
			// TODO: Add support for higher number of channels (i.e., 5.1 channel systems)
			// The current behavior assumes stereo in all cases excluding mono.
			// This may not be the expected behavior, given some audio files with a higher number of channels.
			result[i] = {buf[i * sfInfo.channels], buf[i * sfInfo.channels + 1]};
		}
	}

	return SampleDecoder::Result{std::move(result), static_cast<int>(sfInfo.samplerate)};
}

auto decodeSampleDS(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	// Populated by DrumSynth::GetDSFileSamples
	int_sample_t* dataPtr = nullptr;

	auto ds = DrumSynth{};
	const auto engineRate = Engine::audioEngine()->outputSampleRate();
	const auto frames = ds.GetDSFileSamples(audioFile, dataPtr, DEFAULT_CHANNELS, engineRate);
	const auto data = std::unique_ptr<int_sample_t[]>{dataPtr}; // NOLINT, we have to use a C-style array here

	if (frames <= 0 || !data) { return std::nullopt; }

	auto result = std::vector<SampleFrame>(frames);
	src_short_to_float_array(data.get(), &result[0][0], frames * DEFAULT_CHANNELS);

	return SampleDecoder::Result{std::move(result), static_cast<int>(engineRate)};
}

#ifdef LMMS_HAVE_OGGVORBIS
auto decodeSampleOggVorbis(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	static auto s_read = [](void* buffer, size_t size, size_t count, void* stream) -> size_t {
		auto file = static_cast<QFile*>(stream);
		return file->read(static_cast<char*>(buffer), size * count);
	};

	static auto s_seek = [](void* stream, ogg_int64_t offset, int whence) -> int {
		auto file = static_cast<QFile*>(stream);
		if (whence == SEEK_SET) { file->seek(offset); }
		else if (whence == SEEK_CUR) { file->seek(file->pos() + offset); }
		else if (whence == SEEK_END) { file->seek(file->size() + offset); }
		else { return -1; }
		return 0;
	};

	static auto s_close = [](void* stream) -> int {
		auto file = static_cast<QFile*>(stream);
		file->close();
		return 0;
	};

	static auto s_tell = [](void* stream) -> long {
		auto file = static_cast<QFile*>(stream);
		return file->pos();
	};

	static ov_callbacks s_callbacks = {s_read, s_seek, s_close, s_tell};

	// TODO: Remove use of QFile
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	auto vorbisFile = OggVorbis_File{};
	if (ov_open_callbacks(&file, &vorbisFile, nullptr, 0, s_callbacks) < 0) { return std::nullopt; }

	const auto vorbisInfo = ov_info(&vorbisFile, -1);
	if (vorbisInfo == nullptr) { return std::nullopt; }

	const auto numChannels = vorbisInfo->channels;
	const auto sampleRate = vorbisInfo->rate;
	const auto numSamples = ov_pcm_total(&vorbisFile, -1);
	if (numSamples < 0) { return std::nullopt; }

	auto buffer = std::vector<float>(numSamples);
	auto output = static_cast<float**>(nullptr);

	auto totalSamplesRead = 0;
	while (true)
	{
		auto samplesRead = ov_read_float(&vorbisFile, &output, numSamples, 0);

		if (samplesRead < 0) { return std::nullopt; }
		else if (samplesRead == 0) { break; }

		std::copy_n(*output, samplesRead, buffer.begin() + totalSamplesRead);
		totalSamplesRead += samplesRead;
	}

	auto result = std::vector<SampleFrame>(totalSamplesRead / numChannels);
	for (auto i = std::size_t{0}; i < result.size(); ++i)
	{
		if (numChannels == 1) { result[i] = {buffer[i], buffer[i]}; }
		else if (numChannels > 1) { result[i] = {buffer[i * numChannels], buffer[i * numChannels + 1]}; }
	}

	ov_clear(&vorbisFile);
	return SampleDecoder::Result{std::move(result), static_cast<int>(sampleRate)};
}
#endif // LMMS_HAVE_OGGVORBIS
} // namespace

auto SampleDecoder::supportedAudioTypes() -> const std::vector<AudioType>&
{
	static const auto s_audioTypes = [] {
		auto types = std::vector<AudioType>();

		// Add DrumSynth by default since that support comes from us
		types.push_back(AudioType{"DrumSynth", "ds"});

		auto sfFormatInfo = SF_FORMAT_INFO{};
		auto simpleTypeCount = 0;
		sf_command(nullptr, SFC_GET_SIMPLE_FORMAT_COUNT, &simpleTypeCount, sizeof(int));

		// TODO: Ideally, this code should be iterating over the major formats, but some important extensions such as
		// *.ogg are not included. This is planned for future versions of sndfile.
		for (int simple = 0; simple < simpleTypeCount; ++simple)
		{
			sfFormatInfo.format = simple;
			sf_command(nullptr, SFC_GET_SIMPLE_FORMAT, &sfFormatInfo, sizeof(sfFormatInfo));

			auto it = std::ranges::find(types, sfFormatInfo.extension, &AudioType::extension);
			if (it != types.end()) { continue; }

			auto name = std::string{sfFormatInfo.extension};
			std::ranges::transform(name, name.begin(), [](unsigned char ch) { return std::toupper(ch); });

			types.push_back(AudioType{std::move(name), sfFormatInfo.extension});
		}

		std::ranges::sort(types, {}, &AudioType::name);
		return types;
	}();
	return s_audioTypes;
}

auto SampleDecoder::decode(const QString& audioFile) -> std::optional<Result>
{
	auto result = std::optional<Result>{};
	for (const auto& decoder : decoders)
	{
		result = decoder(audioFile);
		if (result) { break; }
	}

	return result;
}

namespace
{

uint32_t readLeU32(const unsigned char* p)
{
	return static_cast<uint32_t>(p[0])
		| (static_cast<uint32_t>(p[1]) << 8)
		| (static_cast<uint32_t>(p[2]) << 16)
		| (static_cast<uint32_t>(p[3]) << 24);
}

auto readFlacLoopPoints(QFile& file) -> std::optional<std::pair<int, int>>
{
	file.seek(0);
	const QByteArray magic = file.read(4);
	if (magic != "fLaC") { return std::nullopt; }

	int vorbisStart = -1;
	int vorbisEnd = -1;
	int vorbisLength = -1;

	while (!file.atEnd())
	{
		unsigned char hdr[4]{};
		if (file.read(reinterpret_cast<char*>(hdr), 4) != 4) { break; }
		const bool isLast = (hdr[0] & 0x80u) != 0;
		const uint8_t blockType = hdr[0] & 0x7Fu;
		const uint32_t blockLen = (static_cast<uint32_t>(hdr[1]) << 16)
			| (static_cast<uint32_t>(hdr[2]) << 8)
			| static_cast<uint32_t>(hdr[3]);
		if (blockLen > 16u * 1024u * 1024u) { break; }

		if (blockType == 2u && blockLen >= 72u && blockLen <= 65536u)
		{
			// FLAC APPLICATION block — check for "riff" foreign WAV "smpl" chunk (flac --keep-foreign-metadata)
			const QByteArray body = file.read(blockLen);
			if (body.size() == static_cast<qsizetype>(blockLen)
				&& std::memcmp(body.constData(), "riff", 4) == 0)
			{
				const auto smplIdx = body.indexOf("smpl", 4);
				if (smplIdx >= 4 && smplIdx + 8 + 36 + 24 <= body.size())
				{
					const auto* smplData = reinterpret_cast<const unsigned char*>(body.constData() + smplIdx + 8);
					const uint32_t numLoops = readLeU32(smplData + 28);
					if (numLoops > 0u)
					{
						const uint32_t start = readLeU32(smplData + 36 + 8);
						const uint32_t end = readLeU32(smplData + 36 + 12);
						if (end > start && end < 0x7FFFFFFFu)
						{
							// WAV smpl loop_end is inclusive; convert to exclusive frame count matching libsndfile
							return std::pair<int, int>{static_cast<int>(start), static_cast<int>(end + 1u)};
						}
					}
				}
			}
		}
		else if (blockType == 4u && blockLen >= 8u && blockLen <= 65536u)
		{
			// VORBIS_COMMENT block — check standard LOOPSTART / LOOPEND / LOOPLENGTH tags
			const QByteArray body = file.read(blockLen);
			if (body.size() == static_cast<qsizetype>(blockLen))
			{
				const auto* raw = reinterpret_cast<const unsigned char*>(body.constData());
				uint32_t off = 0;
				const uint32_t vendorLen = readLeU32(raw + off);
				off += 4u;
				if (off + vendorLen + 4u <= blockLen)
				{
					off += vendorLen;
					const uint32_t count = readLeU32(raw + off);
					off += 4u;
					for (uint32_t c = 0; c < count && off + 4u <= blockLen; ++c)
					{
						const uint32_t strLen = readLeU32(raw + off);
						off += 4u;
						if (off + strLen > blockLen) { break; }
						const QString entry = QString::fromUtf8(body.constData() + off, static_cast<int>(strLen));
						off += strLen;
						const auto eq = entry.indexOf(QLatin1Char('='));
						if (eq <= 0) { continue; }
						const QString k = entry.left(eq).trimmed().toUpper();
						bool ok = false;
						const int v = entry.mid(eq + 1).trimmed().toInt(&ok);
						if (!ok || v < 0) { continue; }
						if (k == QStringLiteral("LOOPSTART") || k == QStringLiteral("LOOP_START")) { vorbisStart = v; }
						else if (k == QStringLiteral("LOOPEND") || k == QStringLiteral("LOOP_END")) { vorbisEnd = v; }
						else if (k == QStringLiteral("LOOPLENGTH") || k == QStringLiteral("LOOP_LENGTH")) { vorbisLength = v; }
					}
				}
			}
		}
		else
		{
			if (!file.seek(file.pos() + static_cast<qint64>(blockLen))) { break; }
		}

		if (isLast) { break; }
	}

	if (vorbisStart >= 0)
	{
		if (vorbisEnd > vorbisStart) { return std::pair<int, int>{vorbisStart, vorbisEnd}; }
		if (vorbisLength > 0) { return std::pair<int, int>{vorbisStart, vorbisStart + vorbisLength}; }
	}
	return std::nullopt;
}

} // namespace

auto SampleDecoder::readLoopPoints(const QString& audioFile) -> std::optional<std::pair<int, int>>
{
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	if (auto flacLoops = readFlacLoopPoints(file))
	{
		file.close();
		return flacLoops;
	}
	file.seek(0);

	auto sfInfo = SF_INFO{};
	SNDFILE* sndFile = sf_open_fd(file.handle(), SFM_READ, &sfInfo, false);
	if (!sndFile) { return std::nullopt; }

	std::optional<std::pair<int, int>> result;
	SF_INSTRUMENT inst{};
	if (sf_command(sndFile, SFC_GET_INSTRUMENT, &inst, sizeof(inst)) == SF_TRUE
		&& inst.loop_count > 0 && inst.loops[0].end > inst.loops[0].start)
	{
		result = std::pair<int, int>{
			static_cast<int>(inst.loops[0].start),
			static_cast<int>(inst.loops[0].end)};
	}

	sf_close(sndFile);
	file.close();
	return result;
}

} // namespace lmms
