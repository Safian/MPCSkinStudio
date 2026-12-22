// SynthyBoy - core: the user content library (user_content.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/user_content.h"
#include "synthyboy/wav_header.h"

#include "synthyboy/spectral/spectral.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>

#include "sha256.h"
#include "synthyboy/flac_decode.h"
#include "synthyboy/sampleosc/sample_data.h"
#include "synthyboy/sampleosc/wav_reader.h"

namespace synthyboy
{
namespace fs = std::filesystem;

namespace
{
bool safeRelative (const std::string& file)
{
    if (file.empty() || file.front() == '/' || file.front() == '\\' || file.find (':') != std::string::npos || file.find ('\0') != std::string::npos)
        return false;
    size_t pos = 0;
    while (pos <= file.size())
    {
        const size_t next = file.find_first_of ("/\\", pos);
        const std::string part = file.substr (pos, next == std::string::npos ? std::string::npos : next - pos);
        if (part == "..")
            return false;
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    return true;
}

bool writeNewFile (const fs::path& path, const void* bytes, size_t size)
{
    std::error_code ec;
    fs::create_directories (path.parent_path(), ec);
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (! out)
        return false;
    out.write (static_cast<const char*> (bytes), static_cast<std::streamsize> (size));
    out.close();
    return out.good();
}

/** Private, same-filesystem staging so concurrent readers see complete files and concurrent writers do not share a temporary name. */
struct ContentStaging
{
    explicit ContentStaging (const fs::path& parent)
    {
        fs::create_directories (parent);
        static std::atomic<unsigned> nextImport {};
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path candidate = parent / (".import-" + std::to_string (now) + "-" + std::to_string (nextImport.fetch_add (1, std::memory_order_relaxed)));
        if (fs::create_directory (candidate))
            path = candidate;
    }

    ~ContentStaging()
    {
        std::error_code ec;
        if (! path.empty())
            fs::remove_all (path, ec);
    }

    fs::path path;
};

bool matchesDigest (const fs::path& path, const std::string& digest)
{
    std::error_code ec;
    return fs::is_regular_file (path, ec) && Sha256::hashFileHex (path.string()) == digest;
}

bool replaceFromStaging (const fs::path& staged, const fs::path& target)
{
    std::error_code ec;
    fs::create_directories (target.parent_path(), ec);
    if (ec)
        return false;
    fs::rename (staged, target, ec);
    return ! ec;
}

void put16 (std::vector<uint8_t>& b, uint32_t v) { b.push_back (static_cast<uint8_t> (v & 0xFF)); b.push_back (static_cast<uint8_t> ((v >> 8) & 0xFF)); }
void put32 (std::vector<uint8_t>& b, uint32_t v) { put16 (b, v & 0xFFFF); put16 (b, v >> 16); }

std::string sha12 (const std::string& sha) { return sha.substr (0, 12); }

void listDirectory (const fs::path& base, const std::string& pack, const std::string& relBase, ContentKind kind, bool embedded, std::vector<UserContentItem>& out)
{
    std::error_code ec;
    if (! fs::is_directory (base, ec))
        return;
    for (fs::recursive_directory_iterator it (base, fs::directory_options::skip_permission_denied, ec), end; ! ec && it != end; it.increment (ec))
    {
        std::error_code e2;
        if (! it->is_regular_file (e2))
            continue;
        const fs::path& p = it->path();
        std::string ext = p.extension().string();
        std::transform (ext.begin(), ext.end(), ext.begin(), [] (unsigned char c) { return static_cast<char> (std::tolower (c)); });
        if (ext != ".wav")
            continue;
        UserContentItem item;
        item.kind = kind;
        item.embedded = embedded;
        item.ref.pack = pack;
        item.ref.file = (relBase.empty() ? std::string() : relBase + "/") + fs::relative (p, base, e2).generic_string();
        item.ref.name = p.stem().string();
        const auto sz = it->file_size (e2);
        if (e2 || sz == 0 || sz > kMaxContentFileBytes)
            continue;
        item.size = static_cast<uint64_t> (sz);
        item.ref.sha256 = Sha256::hashFileHex (p.string()); // streams in 16 KB chunks instead of loading up to 256 MB into RAM
        if (item.ref.sha256.empty())
            continue;
        out.push_back (std::move (item));
    }
}
} // namespace

std::string sanitizeFileStem (const std::string& name)
{
    std::string s;
    for (char c : name)
    {
        const unsigned char u = static_cast<unsigned char> (c);
        const bool ok = std::isalnum (u) || u >= 0x80 || c == ' ' || c == '-' || c == '_' || c == '#' || c == '(' || c == ')' || c == '.';
        s += ok ? c : '_';
    }
    while (! s.empty() && (s.front() == ' ' || s.front() == '.'))
        s.erase (s.begin());
    while (! s.empty() && (s.back() == ' ' || s.back() == '.'))
        s.pop_back();
    if (s.size() > 80)
    {
        s.resize (80);
        while (! s.empty() && (static_cast<unsigned char> (s.back()) & 0xC0) == 0x80) // do not cut a UTF-8 sequence in half
            s.pop_back();
        if (! s.empty() && static_cast<unsigned char> (s.back()) >= 0xC0)
            s.pop_back();
    }
    return s.empty() ? std::string ("untitled") : s;
}

std::string fileStemOf (const std::string& path)
{
    std::string s = path;
    const size_t slash = s.find_last_of ("/\\");
    if (slash != std::string::npos)
        s = s.substr (slash + 1);
    const size_t dot = s.find_last_of ('.');
    if (dot != std::string::npos && dot > 0 && s.size() - dot <= 6)
        s = s.substr (0, dot);
    return s;
}

// ---- UserContentStore ------------------------------------------------------------------------------------------------------------------

UserContentStore::UserContentStore (const std::string& userDir)
    : root_ (userDir.empty() ? std::string() : (fs::path (userDir) / "content").string())
{
}

void UserContentStore::addPackRoot (const std::string& dir)
{
    if (! dir.empty())
        extraRoots_.push_back (dir);
}

const char* UserContentStore::packFor (ContentKind kind, bool embedded) noexcept
{
    if (embedded)
        return kPackEmbedded;
    switch (kind)
    {
        case ContentKind::wavetable: return kPackWavetables;
        case ContentKind::sample:    return kPackSamples;
        case ContentKind::impulse:   return kPackImpulses;
    }
    return kPackWavetables;
}

const char* UserContentStore::directoryOfUserPack (const std::string& pack) noexcept
{
    if (pack == kPackWavetables) return "wavetables";
    if (pack == kPackSamples)    return "samples";
    if (pack == kPackImpulses)   return "impulses";
    if (pack == kPackEmbedded)   return "embedded";
    if (pack == kPackInstruments) return "instruments";
    return "";
}

bool UserContentStore::readFile (const ContentFileRef& ref, std::vector<uint8_t>& bytes) const
{
    return readFileBounded (ref, bytes, kMaxContentFileBytes, nullptr);
}

bool UserContentStore::readFileBounded (const ContentFileRef& ref, std::vector<uint8_t>& bytes, size_t maxBytes, bool* tooLarge) const
{
    if (tooLarge != nullptr)
        *tooLarge = false;
    if (root_.empty() || ! safeRelative (ref.file) || (! ref.pack.empty() && ! safeRelative (ref.pack)))
        return false;
    const std::string dir = directoryOfUserPack (ref.pack);
    if (! dir.empty())
    {
        ContentFileRef inner = ref;
        inner.pack.clear();
        return DirectoryContentStore ((fs::path (root_) / dir).string()).readFileBounded (inner, bytes, maxBytes, tooLarge);
    }
    if (DirectoryContentStore (root_).readFileBounded (ref, bytes, maxBytes, tooLarge))
        return true;
    if (tooLarge != nullptr && *tooLarge)
        return false;   // the file is there and too large: another root does not make it smaller
    for (const std::string& extra : extraRoots_)
    {
        if (DirectoryContentStore (extra).readFileBounded (ref, bytes, maxBytes, tooLarge))
            return true;
        if (tooLarge != nullptr && *tooLarge)
            return false;
    }
    return false;
}

bool UserContentStore::contains (const ContentFileRef& ref) const
{
    std::vector<uint8_t> bytes;
    return readFile (ref, bytes);
}

bool UserContentStore::addFile (ContentKind kind, const std::string& fileName, const std::vector<uint8_t>& bytes, ContentFileRef& ref, bool embedded)
{
    if (root_.empty() || bytes.empty() || bytes.size() > kMaxContentFileBytes)
        return false;
    try
    {
        const std::string pack = packFor (kind, embedded);
        const std::string sha = Sha256::hashBufferHex (bytes.data(), bytes.size());
        const std::string stem = sanitizeFileStem (fileStemOf (fileName));
        const std::string rel = sha12 (sha) + "/" + stem + ".wav";
        const fs::path full = fs::path (root_) / directoryOfUserPack (pack) / rel;
        if (! matchesDigest (full, sha))
        {
            const ContentStaging staging (full.parent_path());
            if (staging.path.empty())
                return false;
            const fs::path staged = staging.path / "payload";
            if (! writeNewFile (staged, bytes.data(), bytes.size()) || ! matchesDigest (staged, sha) || ! replaceFromStaging (staged, full))
                return false;
        }
        ref.pack = pack;
        ref.file = rel;
        ref.sha256 = sha;
        ref.name = stem;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

bool UserContentStore::addInstrument (const std::string& name, const std::string& sfzText, const std::vector<std::string>& samples,
                                      const std::function<bool (const std::string&, std::vector<uint8_t>&)>& readSample, ContentFileRef& ref)
{
    if (root_.empty() || sfzText.empty() || sfzText.size() > kMaxContentFileBytes || samples.empty())
        return false;
    try
    {
        const fs::path instruments = fs::path (root_) / directoryOfUserPack (kPackInstruments);
        const ContentStaging staging (instruments);
        if (staging.path.empty())
            return false;

        const std::string stem = sanitizeFileStem (fileStemOf (name));
        const std::string definition = stem + ".sfz";
        const std::string sfzSha = Sha256::hashBufferHex (sfzText.data(), sfzText.size());
        Sha256 instrumentHash;
        instrumentHash.update (definition.c_str(), definition.size() + 1);
        instrumentHash.update (sfzSha.data(), sfzSha.size());
        std::vector<uint8_t> bytes;
        std::vector<std::string> sampleDigests;
        sampleDigests.reserve (samples.size());
        for (const auto& sample : samples)
        {
            if (! safeRelative (sample) || ! readSample (sample, bytes) || bytes.empty() || bytes.size() > kMaxContentFileBytes)
                return false;
            const std::string digest = Sha256::hashBufferHex (bytes.data(), bytes.size());
            const fs::path target = staging.path / sample;
            if ((! fs::exists (target) && ! writeNewFile (target, bytes.data(), bytes.size())) || ! matchesDigest (target, digest))
                return false;
            instrumentHash.update (sample.c_str(), sample.size() + 1);
            instrumentHash.update (digest.data(), digest.size());
            sampleDigests.push_back (digest);
        }
        const fs::path sfzPath = staging.path / definition;
        if (fs::exists (sfzPath) || ! writeNewFile (sfzPath, sfzText.data(), sfzText.size()) || ! matchesDigest (sfzPath, sfzSha))
            return false;
        const std::string folder = instrumentHash.hexDigest();
        const fs::path base = instruments / folder;
        std::error_code ec;
        fs::rename (staging.path, base, ec);
        if (ec)
        {
            // The folder identifies these exact bytes. Repair only damaged or missing files, keeping valid files available to readers.
            if (! fs::is_directory (base))
                return false;
            const auto restore = [&] (const std::string& name, const std::string& digest)
            {
                return matchesDigest (base / name, digest) || replaceFromStaging (staging.path / name, base / name);
            };
            for (size_t i = 0; i < samples.size(); ++i)
                if (! restore (samples[i], sampleDigests[i]))
                    return false;
            if (! restore (definition, sfzSha))
                return false;
        }
        ref = { kPackInstruments, folder + "/" + definition, sfzSha, stem };
        return true;
    }
    catch (...)
    {
        return false;
    }
}

std::vector<UserContentItem> UserContentStore::list (ContentKind kind) const
{
    std::vector<UserContentItem> items;
    if (root_.empty())
        return items;
    try
    {
        const char* pack = packFor (kind);
        listDirectory (fs::path (root_) / directoryOfUserPack (pack), pack, {}, kind, false, items);
        std::sort (items.begin(), items.end(), [] (const UserContentItem& a, const UserContentItem& b)
        {
            return a.ref.name != b.ref.name ? a.ref.name < b.ref.name : a.ref.file < b.ref.file;
        });
    }
    catch (...)
    {
        items.clear();
    }
    return items;
}

bool UserContentStore::remove (const ContentFileRef& ref)
{
    const std::string dir = directoryOfUserPack (ref.pack);
    if (root_.empty() || dir.empty() || ! safeRelative (ref.file))
        return false;
    std::error_code ec;
    const fs::path full = fs::path (root_) / dir / ref.file;
    fs::remove (full, ec);
    const fs::path parent = full.parent_path();
    if (parent != fs::path (root_) / dir && fs::is_empty (parent, ec))
        fs::remove (parent, ec);
    return ! fs::exists (full, ec);
}

// ---- state side ------------------------------------------------------------------------------------------------------------------------

void attachWavetable (StateContent& content, int osc, const ContentFileRef& ref, const std::string& author, int frames)
{
    detachWavetable (content, osc);
    ContentWavetable w;
    w.osc = osc;
    w.ref = ref;
    w.author = author;
    w.frames = frames;
    content.wavetables.push_back (std::move (w));
    std::sort (content.wavetables.begin(), content.wavetables.end(), [] (const ContentWavetable& a, const ContentWavetable& b) { return a.osc < b.osc; });
}

void attachSample (StateContent& content, int osc, const ContentFileRef& ref, int sampleRate, int frames, int channels, std::vector<float> slices)
{
    detachSample (content, osc);
    ContentSample s;
    s.osc = osc;
    s.ref = ref;
    s.sampleRate = sampleRate;
    s.frames = frames;
    s.channels = channels;
    s.slices = std::move (slices);
    content.samples.push_back (std::move (s));
    std::sort (content.samples.begin(), content.samples.end(), [] (const ContentSample& a, const ContentSample& b) { return a.osc < b.osc; });
}

void attachImpulse (StateContent& content, const ContentFileRef& ref)
{
    content.impulses.assign (1, ref);
}

void detachWavetable (StateContent& content, int osc)
{
    content.wavetables.erase (std::remove_if (content.wavetables.begin(), content.wavetables.end(), [osc] (const ContentWavetable& w) { return w.osc == osc; }),
                              content.wavetables.end());
}

void attachInstrument (StateContent& content, int osc, const ContentFileRef& ref, int zones)
{
    detachInstrument (content, osc);
    ContentInstrument c;
    c.osc = osc;
    c.ref = ref;
    c.zones = zones;
    content.instruments.push_back (std::move (c));
    std::sort (content.instruments.begin(), content.instruments.end(), [] (const ContentInstrument& a, const ContentInstrument& b) { return a.osc < b.osc; });
}

void detachInstrument (StateContent& content, int osc)
{
    content.instruments.erase (std::remove_if (content.instruments.begin(), content.instruments.end(), [osc] (const ContentInstrument& i) { return i.osc == osc; }), content.instruments.end());
}

void detachSample (StateContent& content, int osc)
{
    content.samples.erase (std::remove_if (content.samples.begin(), content.samples.end(), [osc] (const ContentSample& s) { return s.osc == osc; }),
                           content.samples.end());
}

void detachImpulse (StateContent& content)
{
    content.impulses.clear();
}

bool attachStoredSample (StateContent& content, ParamValues* values, int osc, const ContentFileRef& ref, const IContentStore& store)
{
    std::vector<uint8_t> bytes;
    SampleFacts facts;
    if (osc < 1 || osc > kMaxContentSamples || ! store.readFile (ref, bytes) || ! probeSampleWav (bytes, ref.file, facts))
        return false;
    attachSample (content, osc, ref, facts.sampleRate, static_cast<int> (std::min<int64_t> (facts.frames, 0x7FFFFFFF)), facts.channels);
    if (values != nullptr && facts.rootNote >= 0)
        if (const ParamInfo* info = findParamByKey (("osc" + std::to_string (osc) + ".sample.root").c_str()))
        {
            const int index = findParamIndex (info->id);
            if (index >= 0)
                values->plain[static_cast<size_t> (index)] = static_cast<float> (facts.rootNote);
        }
    return true;
}

bool attachStoredWavetable (StateContent& content, int osc, const ContentFileRef& ref, const IContentStore& store, const std::string& author)
{
    std::vector<uint8_t> bytes;
    wtedit::Wavetable table;
    if (osc < 1 || osc > kMaxContentWavetables || ! store.readFile (ref, bytes) || ! wavetableFromWav (bytes, ref.name, table))
        return false;
    attachWavetable (content, osc, ref, author, static_cast<int> (table.numFrames()));
    return true;
}

std::vector<MissingContent> findMissingContent (const StateContent& content, const IContentStore& store)
{
    std::vector<MissingContent> missing;
    const auto check = [&] (ContentKind kind, int osc, const ContentFileRef& ref)
    {
        std::vector<uint8_t> bytes;
        if (store.readFile (ref, bytes))
            return;
        MissingContent m;
        m.kind = kind;
        m.osc = osc;
        m.ref = ref;
        ContentFileRef noHash = ref;
        noHash.sha256.clear();
        m.reason = ! ref.sha256.empty() && store.readFile (noHash, bytes) ? MissingReason::hashMismatch : MissingReason::notFound;
        missing.push_back(std::move (m));
    };
    for (const auto& w : content.wavetables)
        check (ContentKind::wavetable, w.osc, w.ref);
    for (const auto& s : content.samples)
        check (ContentKind::sample, s.osc, s.ref);
    for (const auto& i : content.impulses)
        check (ContentKind::impulse, 0, i);
    return missing;
}

bool relinkMissing (StateContent& content, const MissingContent& item, const std::vector<uint8_t>& bytes, const std::string& fileName,
                    UserContentStore& store, bool acceptDifferent)
{
    if (bytes.empty())
        return false;
    if (! item.ref.sha256.empty() && ! acceptDifferent && Sha256::hashBufferHex (bytes.data(), bytes.size()) != item.ref.sha256)
        return false;
    ContentFileRef ref;
    if (! store.addFile (item.kind, fileName, bytes, ref))
        return false;
    if (! item.ref.name.empty())
        ref.name = item.ref.name;
    switch (item.kind)
    {
        case ContentKind::wavetable:
            for (auto& w : content.wavetables)
                if (w.osc == item.osc)
                    w.ref = ref;
            break;
        case ContentKind::sample:
            for (auto& s : content.samples)
                if (s.osc == item.osc)
                    s.ref = ref;
            break;
        case ContentKind::impulse:
            if (! content.impulses.empty())
                content.impulses[0] = ref;
            break;
    }
    return true;
}

void dropMissing (StateContent& content, const MissingContent& item)
{
    switch (item.kind)
    {
        case ContentKind::wavetable: detachWavetable (content, item.osc); break;
        case ContentKind::sample:    detachSample (content, item.osc); break;
        case ContentKind::impulse:   detachImpulse (content); break;
    }
}

// ---- audio -----------------------------------------------------------------------------------------------------------------------------

std::vector<uint8_t> encodeWav (const float* left, const float* right, size_t frames, int sampleRate, int bits)
{
    if (left == nullptr || frames == 0 || sampleRate <= 0 || (bits != 16 && bits != 24 && bits != 32))
        return {};
    const int channels = right != nullptr ? 2 : 1;
    const size_t bytesPer = static_cast<size_t> (bits / 8);
    const uint64_t dataBytes64 = static_cast<uint64_t> (frames) * static_cast<uint64_t> (channels) * static_cast<uint64_t> (bytesPer);
    if (dataBytes64 > 0xFFFFFF00u - 64u)
        return {};
    const size_t dataBytes = static_cast<size_t> (dataBytes64);
    std::vector<uint8_t> b;
    b.reserve (44 + dataBytes);
    b.resize (wavheader::kPlainHeaderBytes);
    wavheader::putRiffFmt (b.data(), static_cast<uint32_t> (36 + dataBytes), static_cast<uint32_t> (channels), static_cast<uint32_t> (sampleRate), static_cast<uint32_t> (bits));
    wavheader::putChunkHead (b.data() + wavheader::kRiffFmtBytes, "data", static_cast<uint32_t> (dataBytes));
    const auto sample = [&] (float v)
    {
        v = std::isfinite (v) ? std::max (-1.0f, std::min (1.0f, v)) : 0.0f;
        if (bits == 16)
            put16 (b, static_cast<uint16_t> (static_cast<int16_t> (std::lround (v * 32767.0f))));
        else if (bits == 24)
        {
            const int32_t q = static_cast<int32_t> (std::lround (static_cast<double> (v) * 8388607.0));
            b.push_back (static_cast<uint8_t> (q & 0xFF));
            b.push_back (static_cast<uint8_t> ((q >> 8) & 0xFF));
            b.push_back (static_cast<uint8_t> ((q >> 16) & 0xFF));
        }
        else
        {
            uint32_t u;
            std::memcpy (&u, &v, 4);
            put32 (b, u);
        }
    };
    for (size_t i = 0; i < frames; ++i)
    {
        sample (left[i]);
        if (right != nullptr)
            sample (right[i]);
    }
    return b;
}

bool probeSampleWav (const std::vector<uint8_t>& wav, const std::string& fileName, SampleFacts& facts)
{
    sampleosc::WavInfo info;
    if (! sampleosc::readWavInfo (wav.data(), wav.size(), info))
        return false;
    facts.sampleRate = info.sampleRate;
    facts.channels = info.numChannels;
    facts.frames = info.numFrames;
    const int fromName = sampleosc::parseRootNoteFromFilename (fileName.c_str());
    facts.rootFromName = fromName >= 0;
    facts.rootNote = fromName >= 0 ? fromName : (info.hasRootNote ? info.rootNote : -1);
    facts.hasLoop = info.hasSmplLoop && info.loopStart >= 0 && info.loopEnd > info.loopStart;
    facts.loopStart = info.loopStart;
    facts.loopEnd = info.loopEnd;
    facts.loopType = info.loopType;
    return true;
}

SampleLoopSettings sampleLoopSettings (const SampleFacts& facts) noexcept
{
    SampleLoopSettings s;
    if (!facts.hasLoop || facts.frames < 2 || facts.loopStart < 0 || facts.loopEnd <= facts.loopStart)
        return s;
    const double frames = static_cast<double> (facts.frames);
    s.valid = true;
    s.mode = facts.loopType == 1 ? 3 : (facts.loopType == 2 ? 2 : 1);
    s.startPercent = static_cast<float> (100.0 * std::min (1.0, static_cast<double> (facts.loopStart) / frames));
    s.endPercent = static_cast<float> (100.0 * std::min (1.0, static_cast<double> (facts.loopEnd + 1) / frames));
    return s;
}

bool wavetableFromWav (const std::vector<uint8_t>& wav, const std::string& name, wtedit::Wavetable& out)
{
    std::vector<float> left;
    int sampleRate = 44100;
    if (wav.size() >= 4 && std::memcmp (wav.data(), "fLaC", 4) == 0)
    {
        FlacInfo info;
        std::vector<float> interleaved;
        if (! decodeFlacFloat (wav.data(), wav.size(), 4u * 1024u * 1024u, info, interleaved) || interleaved.empty() || info.channels < 1 || info.channels > 2)
            return false;
        sampleRate = info.sampleRate;
        if (info.channels == 1)
            left = std::move (interleaved);
        else
        {
            left.resize (interleaved.size() / 2u);
            for (size_t i = 0; i < left.size(); ++i)
                left[i] = interleaved[i * 2u];
        }
    }
    else
    {
        std::vector<float> right;
        sampleosc::WavInfo info;
        if (! sampleosc::readWav (wav.data(), wav.size(), left, right, info) || left.empty())
            return false;
        sampleRate = info.sampleRate;
    }
    wtedit::Wavetable table (name);
    table.clear();
    const size_t n = left.size();
    if (n >= wtedit::kWaveformSize && n % wtedit::kWaveformSize == 0)
    {
        const size_t count = std::min<size_t> (wtedit::kMaxFrames, n / wtedit::kWaveformSize);
        for (size_t f = 0; f < count; ++f)
        {
            wtedit::Frame frame;
            std::copy (left.begin() + static_cast<std::ptrdiff_t> (f * wtedit::kWaveformSize), left.begin() + static_cast<std::ptrdiff_t> ((f + 1) * wtedit::kWaveformSize),
                       frame.data.begin());
            if (f == 0)
                table.setFrame (0, frame);
            else
                table.insertFrame (f, frame);
        }
    }
    else
    {
        wtedit::Frame frame;
        wtedit::resampleBuffer (left.data(), n, frame.sampleData(), wtedit::kWaveformSize);
        table.setFrame (0, frame);
    }
    table.setSampleRate (sampleRate > 0 ? sampleRate : 44100.0);
    out = std::move (table);
    return true;
}

std::vector<uint8_t> wavetableToWav (const wtedit::Wavetable& table)
{
    wtedit::ExportOptions options;
    options.format = wtedit::ExportFormat::Wav16Bit;
    std::vector<uint8_t> bytes;
    if (! wtedit::exportWav (table, options, bytes))
        return {};
    return bytes;
}

std::vector<uint8_t> trimSampleWav (const std::vector<uint8_t>& wav, float startNorm, float endNorm)
{
    std::vector<float> left, right;
    sampleosc::WavInfo info;
    if (! sampleosc::readWav (wav.data(), wav.size(), left, right, info) || left.empty())
        return {};
    const double n = static_cast<double> (left.size());
    const size_t a = static_cast<size_t> (std::max (0.0, std::min (n, std::floor (static_cast<double> (std::min (startNorm, endNorm)) * n))));
    const size_t b = static_cast<size_t> (std::max (0.0, std::min (n, std::ceil (static_cast<double> (std::max (startNorm, endNorm)) * n))));
    if (b <= a || b - a < 16)
        return {};
    return encodeWav (left.data() + a, info.numChannels >= 2 ? right.data() + a : nullptr, b - a, info.sampleRate, 24);
}

// ---- SamplePreview ---------------------------------------------------------------------------------------------------------------------

std::shared_ptr<const SamplePreview> SamplePreview::create (const std::vector<uint8_t>& wav, const std::string& fileName)
{
    std::vector<float> left, right;
    sampleosc::WavInfo info;
    if (! sampleosc::readWav (wav.data(), wav.size(), left, right, info, fileName.c_str()) || left.empty())
        return nullptr;
    auto p = std::make_shared<SamplePreview>();
    p->sampleRate_ = info.sampleRate;
    p->channels_ = info.numChannels;
    p->mono_.resize (left.size());
    for (size_t i = 0; i < left.size(); ++i)
        p->mono_[i] = info.numChannels >= 2 ? 0.5f * (left[i] + right[i]) : left[i];
    sampleosc::SampleData data;
    if (data.loadFromFrames (left.data(), info.numChannels >= 2 ? right.data() : nullptr, static_cast<int64_t> (left.size()), info.sampleRate))
        for (const auto& o : data.detectOnsets())
            p->onsets_.emplace_back (o.position, o.strength);
    return p;
}

void SamplePreview::peaks (float startNorm, float endNorm, int columns, std::vector<float>& minOut, std::vector<float>& maxOut) const
{
    minOut.assign (static_cast<size_t> (std::max (columns, 0)), 0.0f);
    maxOut.assign (static_cast<size_t> (std::max (columns, 0)), 0.0f);
    if (mono_.empty() || columns <= 0)
        return;
    const double n = static_cast<double> (mono_.size());
    const double a = std::max (0.0, std::min (1.0, static_cast<double> (startNorm))) * n;
    const double b = std::max (a, std::min (1.0, static_cast<double> (endNorm)) * n);
    for (int c = 0; c < columns; ++c)
    {
        const size_t i0 = static_cast<size_t> (a + (b - a) * c / columns);
        const size_t i1 = std::min (mono_.size(), std::max (i0 + 1, static_cast<size_t> (a + (b - a) * (c + 1) / columns)));
        float lo = mono_[std::min (i0, mono_.size() - 1)], hi = lo;
        for (size_t i = i0; i < i1; ++i)
        {
            lo = std::min (lo, mono_[i]);
            hi = std::max (hi, mono_[i]);
        }
        minOut[static_cast<size_t> (c)] = lo;
        maxOut[static_cast<size_t> (c)] = hi;
    }
}

std::vector<float> SamplePreview::autoSlices (float threshold) const
{
    std::vector<float> slices { 0.0f };
    const float need = 1.0f - std::max (0.0f, std::min (1.0f, threshold));
    for (const auto& o : onsets_)
        if (o.second >= need && o.first > 0.0f && static_cast<int> (slices.size()) < kMaxSampleSlices)
            slices.push_back (o.first);
    return slices;
}

void SamplePreview::spectrogram (float startNorm, float endNorm, int columns, int rows, std::vector<float>& out) const
{
    using namespace spectral;
    columns = std::max (1, columns);
    rows = std::max (1, rows);
    out.assign (static_cast<size_t> (columns) * static_cast<size_t> (rows), 0.0f);
    if (mono_.empty() || sampleRate_ <= 0)
        return;
    startNorm = std::max (0.0f, std::min (1.0f, startNorm));
    endNorm = std::max (startNorm, std::min (1.0f, endNorm));
    static const struct HannWindow
    {
        float w[kFftSize];
        HannWindow() noexcept
        {
            for (int n = 0; n < kFftSize; ++n)
                w[n] = 0.5f - 0.5f * std::cos (6.2831853f * static_cast<float> (n) / kFftSize);
        }
    } hann;
    std::vector<float> re (kFftSize), im (kFftSize);
    const double binHz = static_cast<double> (sampleRate_) / kFftSize;
    std::vector<int> rowK0 (static_cast<size_t> (rows)), rowK1 (static_cast<size_t> (rows));
    double lo = 20.0;
    for (int r = 0; r < rows; ++r)
    {
        const double hi = 20.0 * std::pow (1000.0, static_cast<double> (r + 1) / rows);
        const int k0 = std::max (1, static_cast<int> (lo / binHz));
        rowK0[static_cast<size_t> (r)] = k0;
        rowK1[static_cast<size_t> (r)] = std::min (kBins - 1, std::max (k0, static_cast<int> (hi / binHz)));
        lo = hi;
    }
    const int64_t monoLen = static_cast<int64_t> (mono_.size());
    float peak = 1.0e-9f;
    for (int c = 0; c < columns; ++c)
    {
        const double norm = static_cast<double> (startNorm) + (static_cast<double> (endNorm) - startNorm) * (c + 0.5) / columns;
        const int64_t centre = static_cast<int64_t> (norm * static_cast<double> (monoLen));
        const int64_t base = centre - kFftSize / 2;
        for (int n = 0; n < kFftSize; ++n)
        {
            const int64_t at = base + n;
            re[static_cast<size_t> (n)] = at >= 0 && at < monoLen ? mono_[static_cast<size_t> (at)] * hann.w[n] : 0.0f;
            im[static_cast<size_t> (n)] = 0.0f;
        }
        Fft::instance().forward (re.data(), im.data());
        for (int r = 0; r < rows; ++r)
        {
            const int k0 = rowK0[static_cast<size_t> (r)], k1 = rowK1[static_cast<size_t> (r)];
            float m2 = 0.0f;
            for (int k = k0; k <= k1; ++k)
            {
                const float rk = re[static_cast<size_t> (k)], ik = im[static_cast<size_t> (k)];
                m2 = std::max (m2, rk * rk + ik * ik);
            }
            const float m = std::sqrt (m2);
            out[static_cast<size_t> (c) * static_cast<size_t> (rows) + static_cast<size_t> (r)] = m;
            peak = std::max (peak, m);
        }
    }
    for (float& v : out)
        v = std::max (0.0f, 1.0f + 20.0f * std::log10 (std::max (v, 1.0e-9f) / peak) / 60.0f);
}

float SamplePreview::valueAt (float norm) const
{
    if (mono_.empty())
        return 0.0f;
    const size_t i = static_cast<size_t> (std::max (0.0, std::min (1.0, static_cast<double> (norm))) * static_cast<double> (mono_.size() - 1));
    return mono_[i];
}

float SamplePreview::snapToZero (float norm, int windowFrames) const
{
    if (mono_.size() < 4)
        return norm;
    const int64_t n = static_cast<int64_t> (mono_.size());
    const int64_t centre = static_cast<int64_t> (std::max (0.0, std::min (1.0, static_cast<double> (norm))) * static_cast<double> (n - 1));
    for (int64_t d = 0; d <= windowFrames; ++d)
        for (int sign : { 1, -1 })
        {
            const int64_t i = centre + sign * d;
            if (i < 1 || i >= n)
                continue;
            if (mono_[static_cast<size_t> (i - 1)] <= 0.0f && mono_[static_cast<size_t> (i)] > 0.0f)
                return static_cast<float> (static_cast<double> (i) / static_cast<double> (n - 1));
        }
    return norm;
}

float snapMarker (SnapMode mode, float norm, const SamplePreview* sample, float beatGrid, float loopStart, float loopEnd, float loopTolerance)
{
    norm = std::max (0.0f, std::min (1.0f, norm));
    switch (mode)
    {
        case SnapMode::off:
            return norm;
        case SnapMode::zero:
            return sample != nullptr ? sample->snapToZero (norm) : norm;
        case SnapMode::beats:
            return beatGrid > 1.0e-6f ? std::max (0.0f, std::min (1.0f, std::round (norm / beatGrid) * beatGrid)) : norm;
        case SnapMode::loop:
        {
            const float dStart = std::abs (norm - loopStart), dEnd = std::abs (norm - loopEnd);
            if (std::min (dStart, dEnd) > loopTolerance)
                return norm;
            return dStart <= dEnd ? loopStart : loopEnd;
        }
    }
    return norm;
}

std::string serializeLfoShapeFile (const LfoShapeFile& shape)
{
    std::string s = "{\"format\":\"synthyboy-lfo-shape\",\"version\":1,\"name\":\"";
    for (char c : shape.name)
    {
        if (c == '"' || c == '\\')
        {
            s += '\\';
            s += c;
        }
        else if (static_cast<unsigned char> (c) < 0x20)
            s += ' ';
        else
            s += c;
    }
    s += "\",\"smooth\":";
    s += shape.smooth ? "true" : "false";
    s += ",\"points\":[";
    for (size_t i = 0; i < shape.points.size(); ++i)
    {
        const double px = std::isfinite (shape.points[i].x) ? static_cast<double> (shape.points[i].x) : 0.0;
        const double py = std::isfinite (shape.points[i].y) ? static_cast<double> (shape.points[i].y) : 0.0;
        const double pp = std::isfinite (shape.points[i].power) ? static_cast<double> (shape.points[i].power) : 0.0;
        char buf[96];
        std::snprintf (buf, sizeof buf, "%s{\"x\":%.9g,\"y\":%.9g,\"power\":%.9g}", i > 0 ? "," : "", px, py, pp);
        s += buf;
    }
    s += "]}";
    return s;
}

namespace
{
/** A cursor over the small JSON subset an LFO shape file uses (objects, arrays, strings, numbers, true / false / null). Bounded: nothing allocates beyond the string it returns, nesting is limited. */
struct ShapeJson
{
    const char* p;
    const char* end;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool take (char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool word (const char* w) { const size_t n = std::strlen (w); if (static_cast<size_t> (end - p) >= n && std::memcmp (p, w, n) == 0) { p += n; return true; } return false; }
    bool string (std::string& out)
    {
        ws();
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end && *p != '"')
        {
            char c = *p++;
            if (c == '\\')
            {
                if (p >= end) return false;
                c = *p++;
                if (c == 'u') { if (end - p < 4) return false; p += 4; c = '?'; }
                else if (c == 'n' || c == 't' || c == 'r' || c == 'b' || c == 'f') c = ' ';
            }
            out += c;
        }
        if (p >= end) return false;
        ++p;
        return true;
    }
    bool number (double& out)
    {
        ws();
        char buf[40];
        size_t n = 0;
        while (p + n < end && n + 1 < sizeof buf && (std::isdigit (static_cast<unsigned char> (p[n])) || std::strchr ("+-.eE", p[n]) != nullptr)) ++n;
        if (n == 0) return false;
        std::memcpy (buf, p, n);
        buf[n] = '\0';
        char* stop = nullptr;
        out = std::strtod (buf, &stop);
        if (stop != buf + n || ! std::isfinite (out)) return false;
        p += n;
        return true;
    }
    bool skip (int depth)
    {
        ws();
        if (p >= end || depth > 8) return false;
        std::string s;
        double d;
        if (*p == '"') return string (s);
        if (*p == '{' || *p == '[')
        {
            const char close = *p == '{' ? '}' : ']';
            const bool object = *p == '{';
            ++p;
            if (take (close)) return true;
            do
            {
                if (object && (! string (s) || ! take (':'))) return false;
                if (! skip (depth + 1)) return false;
            } while (take (','));
            return take (close);
        }
        return word ("true") || word ("false") || word ("null") || number (d);
    }
};
} // namespace

bool parseLfoShapeFile (const std::string& text, LfoShapeFile& out)
{
    if (text.empty() || text.size() > (1u << 20)) return false;
    ShapeJson j { text.data(), text.data() + text.size() };
    if (! j.take ('{')) return false;
    LfoShapeFile shape;
    bool format = false, points = false;
    std::string key, str;
    if (! j.take ('}'))
    {
        do
        {
            if (! j.string (key) || ! j.take (':')) return false;
            if (key == "format")
            {
                if (! j.string (str) || str != "synthyboy-lfo-shape") return false;
                format = true;
            }
            else if (key == "name")
            {
                if (! j.string (str)) return false;
                shape.name.clear();
                for (char c : str)
                    if (shape.name.size() < kMaxContentStringBytes) shape.name += static_cast<unsigned char> (c) < 0x20 ? ' ' : c;
            }
            else if (key == "smooth")
            {
                j.ws();
                if (j.word ("true")) shape.smooth = true;
                else if (j.word ("false")) shape.smooth = false;
                else if (! j.skip (0)) return false;
            }
            else if (key == "points")
            {
                if (! j.take ('[')) return false;
                points = true;
                shape.points.clear();
                if (! j.take (']'))
                {
                    do
                    {
                        if (! j.take ('{') || static_cast<int> (shape.points.size()) >= kMaxLfoShapePoints) return false;
                        double x = 0.0, y = 0.0, power = 0.0;
                        if (! j.take ('}'))
                        {
                            do
                            {
                                if (! j.string (key) || ! j.take (':')) return false;
                                double* dst = key == "x" ? &x : key == "y" ? &y : key == "power" ? &power : nullptr;
                                j.ws();
                                if (dst != nullptr && j.p < j.end && (std::isdigit (static_cast<unsigned char> (*j.p)) || *j.p == '-'))
                                {
                                    if (! j.number (*dst)) return false;
                                }
                                else if (! j.skip (0)) return false;
                            } while (j.take (','));
                            if (! j.take ('}')) return false;
                        }
                        ContentPoint pt;
                        pt.x = static_cast<float> (std::max (0.0, std::min (1.0, x)));
                        pt.y = static_cast<float> (std::max (0.0, std::min (1.0, y)));
                        pt.power = static_cast<float> (std::max (-kMaxPointPower, std::min (kMaxPointPower, power)));
                        if (! shape.points.empty() && pt.x < shape.points.back().x) return false;
                        shape.points.push_back (pt);
                    } while (j.take (','));
                    if (! j.take (']')) return false;
                }
            }
            else if (! j.skip (0)) return false;
        } while (j.take (','));
        if (! j.take ('}')) return false;
    }
    if (! format || ! points || shape.points.size() < 2) return false;
    out = std::move (shape);
    return true;
}
} // namespace synthyboy
