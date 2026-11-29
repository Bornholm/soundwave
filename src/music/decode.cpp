#include "music/decode.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>

#define DR_MP3_NO_STDIO
#include <dr_mp3.h>
#define DR_FLAC_NO_STDIO
#include <dr_flac.h>

#include <minimp4.h>
#include <neaacdec.h>

namespace music {

namespace {

uint32_t read32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t read16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t read32be(const unsigned char* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]); }

bool decodeWav(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    int format = 0, bits = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint32_t length = read32(data + pos + 4);
        const unsigned char* body = data + pos + 8;
        if (pos + 8 + length > size && std::memcmp(data + pos, "data", 4) != 0) break;
        if (!std::memcmp(data + pos, "fmt ", 4) && length >= 16) {
            format = read16(body);
            out.channels = read16(body + 2);
            out.sampleRate = int(read32(body + 4));
            bits = read16(body + 14);
            // Format étendu : le vrai code est dans le sous-format.
            if (format == 0xFFFE && length >= 26) format = read16(body + 24);
        } else if (!std::memcmp(data + pos, "data", 4)) {
            const size_t bytes = std::min(size_t(length), size - pos - 8);
            if (out.channels < 1 || out.channels > 8 || out.sampleRate <= 0) break;
            const bool isFloat = format == 3 && bits == 32;
            const bool isInt = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
            if (!isFloat && !isInt) {
                error = "encodage WAV non pris en charge";
                return false;
            }
            const size_t step = size_t(bits / 8), count = bytes / step;
            out.samples.resize(count - count % size_t(out.channels));
            for (size_t i = 0; i < out.samples.size(); ++i) {
                const unsigned char* s = body + i * step;
                float v = 0.0f;
                if (isFloat) std::memcpy(&v, s, 4);
                else if (bits == 8) v = (float(s[0]) - 128.0f) / 128.0f;
                else if (bits == 16) v = float(int16_t(read16(s))) / 32768.0f;
                else if (bits == 24) v = float(int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24) >> 8) / 8388608.0f;
                else v = float(int32_t(read32(s))) / 2147483648.0f;
                out.samples[i] = v;
            }
            return true;
        }
        pos += 8 + size_t(length) + (length & 1);
    }
    error = "fichier WAV invalide";
    return false;
}

bool decodeVorbis(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    int code = 0;
    stb_vorbis* v = stb_vorbis_open_memory(data, int(size), &code, nullptr);
    if (!v) {
        error = "fichier Ogg Vorbis invalide";
        return false;
    }
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    out.sampleRate = int(info.sample_rate);
    out.channels = info.channels > 2 ? 2 : info.channels;
    out.samples.reserve(size_t(stb_vorbis_stream_length_in_samples(v)) * size_t(out.channels));
    float chunk[4096];
    for (;;) {
        const int n = stb_vorbis_get_samples_float_interleaved(v, out.channels, chunk, 4096);
        if (n <= 0) break;
        out.samples.insert(out.samples.end(), chunk, chunk + size_t(n) * size_t(out.channels));
    }
    stb_vorbis_close(v);
    return true;
}

// Recopie des échantillons décodés, en ne gardant que deux canaux au plus.
void adopt(Audio& out, const float* pcm, size_t frames, int channels, int sampleRate) {
    out.sampleRate = sampleRate;
    out.channels = channels > 2 ? 2 : channels;
    out.samples.resize(frames * size_t(out.channels));
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < out.channels; ++c) out.samples[i * size_t(out.channels) + size_t(c)] = pcm[i * size_t(channels) + size_t(c)];
}

bool decodeMp3(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    drmp3_config config{};
    drmp3_uint64 frames = 0;
    float* pcm = drmp3_open_memory_and_read_pcm_frames_f32(data, size, &config, &frames, nullptr);
    if (!pcm || frames == 0 || config.channels == 0) {
        if (pcm) drmp3_free(pcm, nullptr);
        error = "fichier MP3 invalide";
        return false;
    }
    adopt(out, pcm, size_t(frames), int(config.channels), int(config.sampleRate));
    drmp3_free(pcm, nullptr);
    return true;
}

bool decodeFlac(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    unsigned int channels = 0, sampleRate = 0;
    drflac_uint64 frames = 0;
    float* pcm = drflac_open_memory_and_read_pcm_frames_f32(data, size, &channels, &sampleRate, &frames, nullptr);
    if (!pcm || frames == 0 || channels == 0) {
        if (pcm) drflac_free(pcm, nullptr);
        error = "fichier FLAC invalide";
        return false;
    }
    adopt(out, pcm, size_t(frames), int(channels), int(sampleRate));
    drflac_free(pcm, nullptr);
    return true;
}

// AAC : un décodeur FAAD2, qui rend des flottants et ramène tout au plus en
// stéréo. Les trames décodées s'ajoutent à la suite dans `out`.
class AacDecoder {
  public:
    AacDecoder() : handle(NeAACDecOpen()) {
        if (!handle) return;
        NeAACDecConfigurationPtr config = NeAACDecGetCurrentConfiguration(handle);
        config->outputFormat = FAAD_FMT_FLOAT;
        config->downMatrix = 1;
        NeAACDecSetConfiguration(handle, config);
    }
    ~AacDecoder() {
        if (handle) NeAACDecClose(handle);
    }
    AacDecoder(const AacDecoder&) = delete;
    AacDecoder& operator=(const AacDecoder&) = delete;

    NeAACDecHandle handle;

    // Décode une trame. Renvoie le nombre d'octets lus, 0 en cas d'erreur.
    size_t decode(const unsigned char* frame, size_t bytes, Audio& out) {
        NeAACDecFrameInfo info{};
        const float* pcm = static_cast<const float*>(
            NeAACDecDecode(handle, &info, const_cast<unsigned char*>(frame), static_cast<unsigned long>(bytes)));
        if (info.error != 0) return 0;
        if (!pcm || info.samples == 0 || info.channels == 0) return info.bytesconsumed;
        const int channels = info.channels;
        if (out.channels == 0) {
            out.channels = channels > 2 ? 2 : channels;
            out.sampleRate = int(info.samplerate);
        }
        // Le nombre de canaux peut changer d'une trame à l'autre, par exemple
        // quand la stéréo paramétrique s'enclenche : on ramène à celui du début.
        const size_t frames = info.samples / size_t(channels);
        for (size_t i = 0; i < frames; ++i) {
            const float* in = pcm + i * size_t(channels);
            if (channels == out.channels || (channels > 2 && out.channels == 2)) {
                for (int c = 0; c < out.channels; ++c) out.samples.push_back(in[c]);
            } else {
                float sum = 0.0f;
                for (int c = 0; c < channels; ++c) sum += in[c];
                for (int c = 0; c < out.channels; ++c) out.samples.push_back(sum / float(channels));
            }
        }
        return info.bytesconsumed;
    }
};

struct MemoryFile {
    const unsigned char* data;
    size_t size;
};

int readMemory(int64_t offset, void* buffer, size_t size, void* token) {
    const MemoryFile* file = static_cast<const MemoryFile*>(token);
    if (offset < 0 || uint64_t(offset) > file->size || size > file->size - size_t(offset)) return 1;
    std::memcpy(buffer, file->data + offset, size);
    return 0;
}

// M4A : conteneur MP4 avec une piste AAC.
bool decodeM4a(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    MemoryFile file{data, size};
    MP4D_demux_t mp4{};
    if (!MP4D_open(&mp4, readMemory, &file, int64_t(size))) {
        MP4D_close(&mp4);
        error = "fichier M4A invalide";
        return false;
    }
    int track = -1;
    for (unsigned t = 0; t < mp4.track_count && track < 0; t++)
        if (mp4.track[t].handler_type == MP4D_HANDLER_TYPE_SOUN &&
            mp4.track[t].object_type_indication == MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3)
            track = int(t);
    if (track < 0) {
        MP4D_close(&mp4);
        error = "pas de piste AAC dans ce fichier (ALAC non pris en charge)";
        return false;
    }
    const MP4D_track_t& tr = mp4.track[track];
    AacDecoder decoder;
    unsigned long rate = 0;
    unsigned char channels = 0;
    if (!decoder.handle || !tr.dsi ||
        NeAACDecInit2(decoder.handle, tr.dsi, tr.dsi_bytes, &rate, &channels) < 0) {
        MP4D_close(&mp4);
        error = "piste AAC illisible";
        return false;
    }
    unsigned failed = 0;
    for (unsigned i = 0; i < tr.sample_count; i++) {
        unsigned bytes = 0, dts = 0, pts = 0, duration = 0;
        int sync = 0;
        const MP4D_file_offset_t at = MP4D_frame_offset(&mp4, unsigned(track), i, &bytes, &dts, &pts, &duration, &sync);
        if (bytes == 0 || at > size || bytes > size - size_t(at)) break;
        // Une trame abîmée ne coûte qu'un instant de silence ; trop d'erreurs
        // et le fichier est refusé.
        if (decoder.decode(data + at, bytes, out) == 0 && ++failed > 50) break;
    }
    MP4D_close(&mp4);
    if (failed > 50) {
        error = "piste AAC illisible";
        return false;
    }
    return true;
}

// AAC brut : une suite de trames ADTS, chacune avec son en-tête.
bool decodeAdts(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    AacDecoder decoder;
    unsigned long rate = 0;
    unsigned char channels = 0;
    const long skipped = decoder.handle
        ? NeAACDecInit(decoder.handle, const_cast<unsigned char*>(data), static_cast<unsigned long>(size), &rate, &channels)
        : -1;
    if (skipped < 0) {
        error = "fichier AAC invalide";
        return false;
    }
    size_t at = size_t(skipped);
    while (at + 7 <= size) {
        const size_t used = decoder.decode(data + at, size - at, out);
        if (used == 0) break;
        at += used;
    }
    return true;
}

bool isAdts(const unsigned char* data, size_t size) { return size >= 7 && data[0] == 0xFF && (data[1] & 0xF6) == 0xF0; }

} // namespace

std::vector<float> Audio::mono() const {
    std::vector<float> m(frames());
    for (size_t i = 0; i < m.size(); ++i) {
        float sum = 0.0f;
        for (int c = 0; c < channels; ++c) sum += samples[i * size_t(channels) + size_t(c)];
        m[i] = sum / float(channels);
    }
    return m;
}

bool decodeMemory(const unsigned char* data, size_t size, Audio& out, std::string& error) {
    out = Audio{};
    bool ok = false;
    if (size >= 12 && !std::memcmp(data, "RIFF", 4) && !std::memcmp(data + 8, "WAVE", 4)) ok = decodeWav(data, size, out, error);
    else if (size >= 4 && !std::memcmp(data, "OggS", 4)) ok = decodeVorbis(data, size, out, error);
    else if (size >= 4 && !std::memcmp(data, "fLaC", 4)) ok = decodeFlac(data, size, out, error);
    else if (isAdts(data, size)) ok = decodeAdts(data, size, out, error);
    else if (size >= 3 && (!std::memcmp(data, "ID3", 3) || (data[0] == 0xFF && (data[1] & 0xE0) == 0xE0)))
        ok = decodeMp3(data, size, out, error);
    else if (size >= 12 && !std::memcmp(data + 4, "ftyp", 4)) ok = decodeM4a(data, size, out, error);
    else error = "format audio non reconnu";
    if (ok && out.samples.empty()) {
        error = "fichier audio vide";
        ok = false;
    }
    return ok;
}

bool decodeFile(const std::string& path, Audio& out, std::string& error) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        error = "fichier introuvable";
        return false;
    }
    std::vector<unsigned char> data;
    unsigned char chunk[65536];
    for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, file)) > 0;) data.insert(data.end(), chunk, chunk + n);
    std::fclose(file);
    return decodeMemory(data.data(), data.size(), out, error);
}

namespace {

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp == 0) return;
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

// Texte d'une trame ID3 : un octet d'encodage, puis le texte.
std::string id3Text(const unsigned char* p, size_t size) {
    std::string out;
    if (size < 2) return out;
    const int encoding = p[0];
    p++;
    size--;
    if (encoding == 0) {
        for (size_t i = 0; i < size && p[i]; i++) appendUtf8(out, p[i]); // Latin-1
    } else if (encoding == 3) {
        for (size_t i = 0; i < size && p[i]; i++) out += char(p[i]); // déjà en UTF-8
    } else {
        // UTF-16, avec marque d'ordre pour l'encodage 1, gros-boutiste pour le 2.
        bool big = encoding == 2;
        size_t i = 0;
        if (size >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) {
            big = p[0] == 0xFE;
            i = 2;
        }
        for (; i + 1 < size; i += 2) {
            const uint32_t cp = big ? uint32_t(p[i]) << 8 | p[i + 1] : uint32_t(p[i + 1]) << 8 | p[i];
            if (cp == 0) break;
            if (cp >= 0xD800 && cp <= 0xDFFF) continue; // hors du plan de base : ignoré
            appendUtf8(out, cp);
        }
    }
    return out;
}

void id3Tags(const unsigned char* data, size_t size, std::string& artist, std::string& title) {
    if (size < 10 || std::memcmp(data, "ID3", 3) != 0) return;
    const int version = data[3];
    const size_t total = (size_t(data[6] & 0x7F) << 21 | size_t(data[7] & 0x7F) << 14 | size_t(data[8] & 0x7F) << 7 | size_t(data[9] & 0x7F)) + 10;
    const size_t end = std::min(size, total);
    size_t at = 10;
    const size_t head = version == 2 ? 6 : 10;
    while (at + head <= end) {
        const unsigned char* f = data + at;
        if (f[0] == 0) break; // remplissage
        size_t length;
        if (version == 2) length = size_t(f[3]) << 16 | size_t(f[4]) << 8 | f[5];
        else if (version == 4) length = size_t(f[4] & 0x7F) << 21 | size_t(f[5] & 0x7F) << 14 | size_t(f[6] & 0x7F) << 7 | size_t(f[7] & 0x7F);
        else length = size_t(f[4]) << 24 | size_t(f[5]) << 16 | size_t(f[6]) << 8 | f[7];
        if (length == 0 || at + head + length > end) break;
        const bool isTitle = version == 2 ? !std::memcmp(f, "TT2", 3) : !std::memcmp(f, "TIT2", 4);
        const bool isArtist = version == 2 ? !std::memcmp(f, "TP1", 3) : !std::memcmp(f, "TPE1", 4);
        if (isTitle) title = id3Text(f + head, length);
        if (isArtist) artist = id3Text(f + head, length);
        at += head + length;
    }
}

// Commentaire Vorbis « CLÉ=valeur », sans tenir compte de la casse de la clé.
void vorbisComment(const char* text, size_t length, std::string& artist, std::string& title) {
    auto match = [&](const char* key) {
        const size_t n = std::strlen(key);
        if (length <= n || text[n] != '=') return false;
        for (size_t i = 0; i < n; i++)
            if ((text[i] | 0x20) != (key[i] | 0x20)) return false;
        return true;
    };
    if (match("title")) title.assign(text + 6, length - 6);
    if (match("artist")) artist.assign(text + 7, length - 7);
}

void flacTags(const unsigned char* data, size_t size, std::string& artist, std::string& title) {
    size_t at = 4;
    while (at + 4 <= size) {
        const bool last = data[at] & 0x80;
        const int type = data[at] & 0x7F;
        const size_t length = size_t(data[at + 1]) << 16 | size_t(data[at + 2]) << 8 | data[at + 3];
        at += 4;
        if (at + length > size) return;
        if (type == 4) {
            const unsigned char* p = data + at;
            const unsigned char* stop = p + length;
            if (stop - p < 4) return;
            const uint32_t vendor = read32(p);
            p += 4;
            if (size_t(stop - p) < size_t(vendor) + 4) return;
            p += vendor;
            const uint32_t count = read32(p);
            p += 4;
            for (uint32_t i = 0; i < count && stop - p >= 4; i++) {
                const uint32_t n = read32(p);
                p += 4;
                if (size_t(stop - p) < n) return;
                vorbisComment(reinterpret_cast<const char*>(p), n, artist, title);
                p += n;
            }
            return;
        }
        at += length;
        if (last) return;
    }
}

// Étiquettes d'un M4A : les boîtes « ©nam » et « ©ART » de la liste ilst,
// chacune suivie d'une boîte « data » qui porte le texte en UTF-8. On les
// cherche dans la boîte moov, au début ou à la fin du fichier.
void mp4Tags(const unsigned char* data, size_t size, std::string& artist, std::string& title) {
    auto box = [&](size_t from, size_t to, const char* type, size_t& start, size_t& end) {
        for (size_t at = from; at + 8 <= to;) {
            size_t length = read32be(data + at);
            size_t head = 8;
            if (length == 1 && at + 16 <= to) {
                const uint64_t big = uint64_t(read32be(data + at + 8)) << 32 | read32be(data + at + 12);
                if (big > to - at) return false;
                length = size_t(big);
                head = 16;
            } else if (length == 0) {
                length = to - at;
            }
            if (length < head || length > to - at) return false;
            if (!std::memcmp(data + at + 4, type, 4)) {
                start = at + head;
                end = at + length;
                return true;
            }
            at += length;
        }
        return false;
    };
    size_t moov0, moov1, udta0, udta1, meta0, meta1, ilst0, ilst1;
    if (!box(0, size, "moov", moov0, moov1) || !box(moov0, moov1, "udta", udta0, udta1) ||
        !box(udta0, udta1, "meta", meta0, meta1))
        return;
    // meta est une boîte pleine : version et drapeaux avant ses enfants.
    if (meta0 + 4 > meta1 || !box(meta0 + 4, meta1, "ilst", ilst0, ilst1)) return;
    auto text = [&](const char* type, std::string& into) {
        size_t item0, item1, data0, data1;
        if (!box(ilst0, ilst1, type, item0, item1) || !box(item0, item1, "data", data0, data1)) return;
        // Type (1 pour UTF-8) et langue, puis le texte.
        if (data0 + 8 > data1 || read32be(data + data0) != 1) return;
        into.assign(reinterpret_cast<const char*>(data + data0 + 8), data1 - data0 - 8);
    };
    text("\xA9nam", title);
    text("\xA9" "ART", artist);
}

} // namespace

std::string titleOf(const unsigned char* data, size_t size) {
    std::string artist, title;
    if (size >= 3 && !std::memcmp(data, "ID3", 3)) {
        id3Tags(data, size, artist, title);
    } else if (size >= 4 && !std::memcmp(data, "fLaC", 4)) {
        flacTags(data, size, artist, title);
    } else if (size >= 12 && !std::memcmp(data + 4, "ftyp", 4)) {
        mp4Tags(data, size, artist, title);
    } else if (size >= 4 && !std::memcmp(data, "OggS", 4)) {
        int code = 0;
        if (stb_vorbis* v = stb_vorbis_open_memory(data, int(size), &code, nullptr)) {
            const stb_vorbis_comment comments = stb_vorbis_get_comment(v);
            for (int i = 0; i < comments.comment_list_length; i++)
                vorbisComment(comments.comment_list[i], std::strlen(comments.comment_list[i]), artist, title);
            stb_vorbis_close(v);
        }
    }
    // Les étiquettes peuvent contenir n'importe quoi : pas de caractère de contrôle.
    auto clean = [](std::string& text) {
        std::string out;
        for (char c : text)
            if (static_cast<unsigned char>(c) >= 32) out += c;
        while (!out.empty() && out.back() == ' ') out.pop_back();
        text = out;
    };
    clean(artist);
    clean(title);
    if (title.empty()) return "";
    return artist.empty() ? title : artist + " - " + title;
}

std::string titleOfFile(const ReadAt& read, uint64_t fileSize) {
    // Les étiquettes ID3, Vorbis et FLAC sont au début du fichier.
    std::vector<unsigned char> head(static_cast<size_t>(std::min<uint64_t>(fileSize, 256u * 1024u)));
    head.resize(read(0, head.data(), head.size()));
    const bool mp4 = head.size() >= 12 && !std::memcmp(head.data() + 4, "ftyp", 4);
    if (!mp4) return titleOf(head.data(), head.size());
    // M4A : les boîtes du premier niveau, d'en-tête en en-tête, jusqu'à moov.
    uint64_t at = 0;
    for (int boxes = 0; at + 8 <= fileSize && boxes < 64; boxes++) {
        unsigned char h[16];
        if (read(at, h, 8) != 8) break;
        uint64_t length = read32be(h);
        uint64_t header = 8;
        if (length == 1) {
            if (read(at + 8, h + 8, 8) != 8) break;
            length = uint64_t(read32be(h + 8)) << 32 | read32be(h + 12);
            header = 16;
        } else if (length == 0) {
            length = fileSize - at;
        }
        if (length < header || length > fileSize - at) break;
        if (!std::memcmp(h + 4, "moov", 4)) {
            if (length > 16u * 1024u * 1024u) break;
            // Une boîte ftyp vide, puis moov : de quoi lire les étiquettes.
            std::vector<unsigned char> buffer = {0, 0, 0, 8, 'f', 't', 'y', 'p'};
            buffer.resize(8 + static_cast<size_t>(length));
            if (read(at, buffer.data() + 8, static_cast<size_t>(length)) != length) break;
            return titleOf(buffer.data(), buffer.size());
        }
        at += length;
    }
    return "";
}

} // namespace music
