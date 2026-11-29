#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Décodage complet d'un fichier audio en mémoire. Formats : Ogg Vorbis, MP3,
// FLAC et WAV.
namespace music {

struct Audio {
    int sampleRate = 0;
    int channels = 0;
    std::vector<float> samples; // entrelacés

    size_t frames() const { return channels ? samples.size() / size_t(channels) : 0; }
    std::vector<float> mono() const;
};

// Renvoie false et remplit `error` si le fichier est illisible.
bool decodeFile(const std::string& path, Audio& out, std::string& error);
bool decodeMemory(const unsigned char* data, size_t size, Audio& out, std::string& error);

// Titre lu dans les étiquettes du fichier, sous la forme « Artiste - Titre »,
// en UTF-8. Vide si le fichier n'en porte pas. Le début du fichier suffit.
std::string titleOf(const unsigned char* data, size_t size);

// Comme titleOf, sur un fichier lu par morceaux : `read` remplit `size`
// octets à partir de `offset` et renvoie le nombre d'octets lus. Pour un M4A,
// cherche la boîte moov où qu'elle soit, souvent à la fin du fichier.
using ReadAt = std::function<size_t(uint64_t offset, void* into, size_t size)>;
std::string titleOfFile(const ReadAt& read, uint64_t fileSize);

} // namespace music
