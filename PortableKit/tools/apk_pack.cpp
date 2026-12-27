// Finishes an Android app on the player's computer, without the Android SDK:
//
//   apk_pack <base.apk> <out.apk> --key FILE [--lib NAME=FILE]... [--assets DIR]... [--disc ISO]
//
// base.apk is the app without its game, unsigned (tools/make_android_kit.py).
// Every --lib goes to lib/arm64-v8a/libNAME.so (compressed: the app has
// extractNativeLibs), everything under --assets to assets/, and bundled.txt,
// the list the app unpacks from, is written anew. The disc image is stored as
// assets/disc.iso and is not in that list: the game reads it inside the app. Then the APK is aligned and
// signed as Google's apksigner does it (APK Signature Schemes v2 and v3, RSA
// 2048 with SHA-256, entries and signature padded to 4096 bytes): given the same
// key and entries, the two write the same file. (A v2-only
// app with an ECDSA key did not install on a phone, and this form did.) The
// key in FILE is made the first time: an app signed with another
// one does not install over this one, so the file is worth keeping.

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "../third_party/stb_image_write.h"

#define NOMINMAX
#include <windows.h>

#include <bcrypt.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {

void check(bool good, const std::string &what) {
    if (!good) throw std::runtime_error(what);
}

template <typename T> void put(Bytes &out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) >> (8u * i)));
}
template <typename T> T get(const Bytes &in, std::size_t at) {
    check(at + sizeof(T) <= in.size(), "the base APK is damaged");
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) value |= static_cast<std::uint64_t>(in[at + i]) << (8u * i);
    return static_cast<T>(value);
}
void add(Bytes &out, const Bytes &more) { out.insert(out.end(), more.begin(), more.end()); }

// A field with its length before it, as the signing block has them.
Bytes sized(const Bytes &value) {
    Bytes out;
    put(out, static_cast<std::uint32_t>(value.size()));
    add(out, value);
    return out;
}
Bytes joined(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes &part : parts) add(out, part);
    return out;
}

Bytes read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    check(static_cast<bool>(in), "cannot read " + path.string());
    Bytes data(static_cast<std::size_t>(fs::file_size(path)));
    in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
    check(static_cast<std::size_t>(in.gcount()) == data.size(), "cannot read all of " + path.string());
    return data;
}

// `before`: the CRC of what came before, for a file read in pieces.
std::uint32_t crc32(const Bytes &data, std::uint32_t before = 0u) {
    static const std::vector<std::uint32_t> table = [] {
        std::vector<std::uint32_t> made(256u);
        for (std::uint32_t i = 0; i < 256u; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1u) : c >> 1u;
            made[i] = c;
        }
        return made;
    }();
    std::uint32_t crc = ~before;
    for (const std::uint8_t byte : data) crc = table[(crc ^ byte) & 0xFFu] ^ (crc >> 8u);
    return ~crc;
}

// ---- Windows' own cryptography ----

class Sha256 {
public:
    Sha256() { check(BCryptCreateHash(algorithm(), &hash_, nullptr, 0, nullptr, 0, 0) >= 0, "no SHA-256"); }
    ~Sha256() { BCryptDestroyHash(hash_); }
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    void update(const void *data, std::size_t size) {
        check(BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void *>(data)), static_cast<ULONG>(size), 0) >= 0, "SHA-256 failed");
    }
    Bytes finish() {
        Bytes digest(32u);
        check(BCryptFinishHash(hash_, digest.data(), 32u, 0) >= 0, "SHA-256 failed");
        return digest;
    }

private:
    static BCRYPT_ALG_HANDLE algorithm() {
        static BCRYPT_ALG_HANDLE handle = nullptr;
        if (handle == nullptr)
            check(BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0, "no SHA-256");
        return handle;
    }
    BCRYPT_HASH_HANDLE hash_ = nullptr;
};
Bytes sha256(const Bytes &data) {
    Sha256 hash;
    hash.update(data.data(), data.size());
    return hash.finish();
}

// ---- DER, as much as one certificate needs ----

Bytes der(std::uint8_t tag, const Bytes &value) {
    Bytes out{tag};
    if (value.size() < 128u) {
        out.push_back(static_cast<std::uint8_t>(value.size()));
    } else {
        out.push_back(0x82u);
        out.push_back(static_cast<std::uint8_t>(value.size() >> 8u));
        out.push_back(static_cast<std::uint8_t>(value.size()));
    }
    add(out, value);
    return out;
}
Bytes der_integer(const std::uint8_t *data, std::size_t size) {
    while (size > 1u && *data == 0u) ++data, --size;
    Bytes value;
    if ((*data & 0x80u) != 0u) value.push_back(0u);
    value.insert(value.end(), data, data + size);
    return der(0x02u, value);
}
Bytes text(const char *value) { return Bytes(value, value + std::strlen(value)); }

class Signer {
public:
    explicit Signer(const fs::path &file) {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        check(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0) >= 0, "no RSA");
        Bytes blob;
        const bool kept = fs::exists(file);
        if (kept) {
            const Bytes data = read_file(file);
            check(data.size() > 16u && std::memcmp(data.data(), kMagic, 8u) == 0, file.string() + " is not a signing key");
            const std::uint32_t size = get<std::uint32_t>(data, 8u);
            check(size < data.size() - 12u, file.string() + " is cut short");
            blob.assign(data.begin() + 12, data.begin() + 12 + size);
            certificate_.assign(data.begin() + 12 + size, data.end());
            check(BCryptImportKeyPair(algorithm, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, &key_, blob.data(),
                                      static_cast<ULONG>(blob.size()), 0) >= 0, file.string() + " is damaged");
        } else {
            check(BCryptGenerateKeyPair(algorithm, &key_, 2048u, 0) >= 0 && BCryptFinalizeKeyPair(key_, 0) >= 0,
                  "cannot make a signing key");
            ULONG size = 0;
            check(BCryptExportKey(key_, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, nullptr, 0, &size, 0) >= 0, "cannot keep the key");
            blob.resize(size);
            check(BCryptExportKey(key_, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, blob.data(), size, &size, 0) >= 0, "cannot keep the key");
        }
        // After the blob's header: the public exponent, then the modulus.
        BCRYPT_RSAKEY_BLOB head{};
        check(blob.size() >= sizeof head, "the signing key is damaged");
        std::memcpy(&head, blob.data(), sizeof head);
        check(head.cbModulus == 256u && head.cbPublicExp <= 8u && blob.size() >= sizeof head + head.cbPublicExp + 256u,
              "the signing key is damaged");
        const std::uint8_t *exponent = blob.data() + sizeof head;
        const Bytes key = der(0x30u, joined({der_integer(exponent + head.cbPublicExp, 256u), der_integer(exponent, head.cbPublicExp)}));
        Bytes bits{0x00u};
        add(bits, key);
        const Bytes rsa{0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01, 0x05, 0x00};
        public_key_ = der(0x30u, joined({der(0x30u, rsa), der(0x03u, bits)}));
        if (!kept) {
            make_certificate();
            Bytes data(kMagic, kMagic + 8);
            put(data, static_cast<std::uint32_t>(blob.size()));
            add(data, blob);
            add(data, certificate_);
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            out.close();
            check(static_cast<bool>(out), "cannot write " + file.string());
        }
    }

    Bytes sign(const Bytes &data) const {
        Bytes digest = sha256(data), out(256u);
        ULONG size = 0;
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        check(BCryptSignHash(key_, &padding, digest.data(), 32u, out.data(), 256u, &size, BCRYPT_PAD_PKCS1) >= 0 && size == 256u,
              "signing failed");
        return out;
    }
    const Bytes &certificate() const { return certificate_; }
    const Bytes &public_key() const { return public_key_; }

private:
    static constexpr char kMagic[9] = "APKKEY02";

    // Self-signed, naming nobody.
    void make_certificate() {
        const Bytes rsa_sha256 = der(0x30u, {0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B, 0x05, 0x00});
        const Bytes name = der(0x30u, der(0x31u, der(0x30u, joined({Bytes{0x06, 0x03, 0x55, 0x04, 0x03},
                                                                    der(0x13u, text("Own build"))}))));
        const Bytes validity = der(0x30u, joined({der(0x17u, text("200101000000Z")), der(0x17u, text("491231235959Z"))}));
        Bytes serial = sha256(public_key_);
        // The key's identifier, as other tools add it.
        const Bytes identifier(serial.begin() + 8, serial.begin() + 28);
        const Bytes extensions = der(0xA3u, der(0x30u, der(0x30u, joined({Bytes{0x06, 0x03, 0x55, 0x1D, 0x0E},
                                                                          der(0x04u, der(0x04u, identifier))}))));
        serial.resize(8u);
        serial[0] = static_cast<std::uint8_t>((serial[0] & 0x7Fu) | 0x40u);
        const Bytes body = der(0x30u, joined({der(0xA0u, Bytes{0x02, 0x01, 0x02}), der(0x02u, serial), rsa_sha256, name,
                                              validity, name, public_key_, extensions}));
        Bytes signature{0x00u};
        add(signature, sign(body));
        certificate_ = der(0x30u, joined({body, rsa_sha256, der(0x03u, signature)}));
    }

    BCRYPT_KEY_HANDLE key_ = nullptr;
    Bytes certificate_, public_key_;
};

// ---- The ZIP ----

class Writer {
public:
    explicit Writer(const fs::path &path) : path_(path), file_(path, std::ios::binary | std::ios::trunc | std::ios::out | std::ios::in) {
        check(static_cast<bool>(file_), "cannot write " + path.string());
    }

    // `data` as it goes into the file: `method` 0 stored, 8 deflated.
    void entry(const std::string &name, std::uint16_t method, std::uint32_t crc, std::uint32_t size, const Bytes &data) {
        begin(name, method, crc, size, static_cast<std::uint32_t>(data.size()));
        write(data);
    }
    // A file as it is, read in pieces: a disc image is larger than is good to
    // hold in memory. Read once for its CRC, which comes first in the ZIP.
    void stored_file(const std::string &name, const fs::path &file) {
        const std::uint64_t size = fs::file_size(file);
        check(size < 0xFFFFFFFFu, file.string() + " is too large for an app");
        const auto pieces = [&](const auto &use) {
            std::ifstream in(file, std::ios::binary);
            Bytes piece;
            for (std::uint64_t left = size; left != 0u; left -= piece.size()) {
                piece.resize(static_cast<std::size_t>(std::min<std::uint64_t>(left, 8u << 20u)));
                check(static_cast<bool>(in.read(reinterpret_cast<char *>(piece.data()), static_cast<std::streamsize>(piece.size()))),
                      "cannot read " + file.string());
                use(piece);
            }
        };
        std::uint32_t crc = 0u;
        pieces([&](const Bytes &piece) { crc = crc32(piece, crc); });
        begin(name, 0u, crc, static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(size));
        pieces([&](const Bytes &piece) { write(piece); });
    }

private:
    void begin(const std::string &name, std::uint16_t method, std::uint32_t crc, std::uint32_t size, std::uint32_t packed) {
        check(names_.insert(name).second, name + " is there twice");
        // Android maps what is stored: at 4 bytes, a library at a page. The
        // extra field 0xD935 that says so is apksigner's.
        const std::uint64_t align = name.ends_with(".so") ? 16384u : 4u;
        Bytes extra;
        if (method == 0u) {
            const std::uint64_t start = at_ + 30u + name.size() + 6u;
            const std::uint16_t padding = static_cast<std::uint16_t>((align - start % align) % align);
            put<std::uint16_t>(extra, 0xD935u);
            put<std::uint16_t>(extra, static_cast<std::uint16_t>(2u + padding));
            put<std::uint16_t>(extra, static_cast<std::uint16_t>(align));
            extra.insert(extra.end(), padding, 0u);
        }
        Bytes head;
        put<std::uint32_t>(head, 0x04034B50u);
        put<std::uint16_t>(head, 20u);
        const auto fields = [&](Bytes &out) {
            put<std::uint16_t>(out, 0x0800u);  // UTF-8 names
            put<std::uint16_t>(out, method);
            put<std::uint16_t>(out, 0u);
            put<std::uint16_t>(out, 0x0021u);  // 1 January 1980
            put<std::uint32_t>(out, crc);
            put<std::uint32_t>(out, packed);
            put<std::uint32_t>(out, size);
            put<std::uint16_t>(out, static_cast<std::uint16_t>(name.size()));
        };
        fields(head);
        put<std::uint16_t>(head, static_cast<std::uint16_t>(extra.size()));
        head.insert(head.end(), name.begin(), name.end());
        add(head, extra);

        put<std::uint32_t>(directory_, 0x02014B50u);
        put<std::uint16_t>(directory_, 20u);
        put<std::uint16_t>(directory_, 20u);
        fields(directory_);
        put<std::uint16_t>(directory_, 0u);
        put<std::uint16_t>(directory_, 0u);
        put<std::uint16_t>(directory_, 0u);
        put<std::uint16_t>(directory_, 0u);
        put<std::uint32_t>(directory_, 0u);
        put<std::uint32_t>(directory_, static_cast<std::uint32_t>(at_));
        directory_.insert(directory_.end(), name.begin(), name.end());
        ++count_;
        write(head);
    }

public:
    void whole(const std::string &name, const Bytes &data, bool compress = false) {
        Bytes smaller;
        if (compress && !data.empty()) {
            int size = 0;
            unsigned char *zlib = stbi_zlib_compress(const_cast<unsigned char *>(data.data()), static_cast<int>(data.size()), &size, 8);
            // The deflate stream without zlib's two bytes before and four after.
            if (zlib != nullptr && size > 6) smaller.assign(zlib + 2, zlib + size - 4);
            STBIW_FREE(zlib);
        }
        const bool use = !smaller.empty() && smaller.size() < data.size();
        entry(name, use ? 8u : 0u, crc32(data), static_cast<std::uint32_t>(data.size()), use ? smaller : data);
    }

    void finish(const Signer &signer) {
        file_.seekp(0, std::ios::end);
        write(Bytes((4096u - at_ % 4096u) % 4096u, 0u));
        const std::uint64_t entries_end = at_;
        const auto tail = [&](std::uint64_t directory_at) {
            Bytes out;
            put<std::uint32_t>(out, 0x06054B50u);
            put<std::uint32_t>(out, 0u);
            put<std::uint16_t>(out, count_);
            put<std::uint16_t>(out, count_);
            put<std::uint32_t>(out, static_cast<std::uint32_t>(directory_.size()));
            put<std::uint32_t>(out, static_cast<std::uint32_t>(directory_at));
            put<std::uint16_t>(out, 0u);
            return out;
        };
        // What is signed: every megabyte of the entries, of the directory and
        // of the end record, the last as if the signature were not there.
        std::vector<Bytes> digests;
        const auto chunk = [&](const std::uint8_t *data, std::size_t size) {
            Bytes head{0xA5u};
            put(head, static_cast<std::uint32_t>(size));
            Sha256 hash;
            hash.update(head.data(), head.size());
            hash.update(data, size);
            digests.push_back(hash.finish());
        };
        constexpr std::size_t kChunk = 1u << 20u;
        file_.flush();
        file_.seekg(0);
        Bytes piece(kChunk);
        for (std::uint64_t left = entries_end; left != 0u;) {
            const std::size_t size = static_cast<std::size_t>(std::min<std::uint64_t>(left, kChunk));
            check(static_cast<bool>(file_.read(reinterpret_cast<char *>(piece.data()), static_cast<std::streamsize>(size))),
                  "cannot read " + path_.string() + " back");
            chunk(piece.data(), size);
            left -= size;
        }
        for (const Bytes &part : {directory_, tail(entries_end)})
            for (std::size_t at = 0; at < part.size(); at += kChunk) chunk(part.data() + at, std::min(kChunk, part.size() - at));
        Bytes all{0x5Au};
        put(all, static_cast<std::uint32_t>(digests.size()));
        for (const Bytes &digest : digests) add(all, digest);

        constexpr std::uint32_t kRsaSha256 = 0x0103u, kSchemeV2 = 0x7109871Au, kSchemeV3 = 0xF05368C0u, kPadding = 0x42726577u;
        const auto with_algorithm = [&](const Bytes &value) {
            Bytes out;
            put(out, kRsaSha256);
            add(out, sized(value));
            return sized(sized(out));
        };
        const auto words = [](std::initializer_list<std::uint32_t> values) {
            Bytes out;
            for (const std::uint32_t value : values) put(out, value);
            return out;
        };
        const Bytes digest = with_algorithm(sha256(all)), certificate = sized(sized(signer.certificate()));
        // v2 says that v3 is there too, so that taking v3 away is noticed (the last zero is apksigner's).
        const Bytes data2 = joined({digest, certificate, sized(sized(words({0xBEEFF00Du, 3u}))), words({0u})});
        const Bytes v2 = sized(sized(joined({sized(data2), with_algorithm(signer.sign(data2)), sized(signer.public_key())})));
        // v3 names the Android versions it is for: 7 and every later one.
        const Bytes range = words({24u, 0x7FFFFFFFu});
        const Bytes data3 = joined({digest, certificate, range, sized(Bytes{})});
        const Bytes v3 = sized(sized(joined({sized(data3), range, with_algorithm(signer.sign(data3)), sized(signer.public_key())})));
        Bytes pairs;
        const auto pair = [&](std::uint32_t id, const Bytes &value) {
            put(pairs, static_cast<std::uint64_t>(4u + value.size()));
            put(pairs, id);
            add(pairs, value);
        };
        pair(kSchemeV2, v2);
        pair(kSchemeV3, v3);
        // The whole block a multiple of 4096: 8 + pairs + 12 + padding + 8 + 16.
        pair(kPadding, Bytes((4096u - (pairs.size() + 44u) % 4096u) % 4096u, 0u));
        Bytes block;
        const std::uint64_t block_size = pairs.size() + 24u;
        put(block, block_size);
        add(block, pairs);
        put(block, block_size);
        add(block, text("APK Sig Block 42"));

        file_.seekp(0, std::ios::end);
        write(block);
        const std::uint64_t directory_at = at_;
        write(directory_);
        write(tail(directory_at));
        check(at_ < 0xFFFFFFFFu, "the app would be larger than 4 GB");
        file_.close();
        check(!file_.fail(), "cannot write " + path_.string() + ": is the disk full?");
    }

private:
    void write(const Bytes &data) {
        file_.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        check(static_cast<bool>(file_), "cannot write " + path_.string() + ": is the disk full?");
        at_ += data.size();
    }

    fs::path path_;
    std::fstream file_;
    std::uint64_t at_ = 0;
    std::uint16_t count_ = 0;
    Bytes directory_;
    std::set<std::string> names_;
};

std::string utf8(const fs::path &path) {
    const std::u8string value = path.generic_u8string();
    return std::string(value.begin(), value.end());
}

int run(const std::vector<fs::path> &arguments) {
    std::vector<fs::path> plain, assets;
    std::vector<std::pair<std::string, fs::path>> libraries;
    fs::path key, disc;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string word = utf8(arguments[i]);
        if (!word.starts_with("--")) {
            plain.push_back(arguments[i]);
            continue;
        }
        check(i + 1u < arguments.size(), word + " needs a value");
        const fs::path value = arguments[++i];
        if (word == "--key") key = value;
        else if (word == "--disc") disc = value;
        else if (word == "--lib") {
            const std::string pair = utf8(value);
            const std::size_t equals = pair.find('=');
            check(equals != std::string::npos && equals != 0u, "--lib needs NAME=FILE");
            libraries.emplace_back(pair.substr(0, equals), fs::path(value.native().substr(value.native().find(L'=') + 1u)));
        }
        else if (word == "--assets") assets.push_back(value);
        else throw std::runtime_error("unknown option " + word);
    }
    check(plain.size() == 2u && !key.empty(), "apk_pack <base.apk> <out.apk> --key FILE [--lib NAME=FILE]... [--assets DIR]... [--disc ISO]");
    const Bytes base = read_file(plain[0]);
    const Signer signer(key);

    fs::path partial = plain[1];
    partial += ".part";
    {
        Writer out(partial);
        // The base, entry by entry.
        std::size_t end = base.size() >= 22u ? base.size() - 22u : 0u;
        while (end > 0u && get<std::uint32_t>(base, end) != 0x06054B50u) --end;
        check(end > 0u, plain[0].string() + " is not an APK");
        std::vector<std::string> bundled;
        std::size_t at = get<std::uint32_t>(base, end + 16u);
        for (std::uint16_t left = get<std::uint16_t>(base, end + 10u); left != 0u; --left) {
            check(get<std::uint32_t>(base, at) == 0x02014B50u, "the base APK is damaged");
            const std::uint16_t method = get<std::uint16_t>(base, at + 10u);
            const std::uint32_t crc = get<std::uint32_t>(base, at + 16u), packed = get<std::uint32_t>(base, at + 20u),
                                size = get<std::uint32_t>(base, at + 24u), local = get<std::uint32_t>(base, at + 42u);
            const std::size_t name_size = get<std::uint16_t>(base, at + 28u);
            check(at + 46u + name_size <= base.size(), "the base APK is damaged");
            const std::string name(base.begin() + static_cast<std::ptrdiff_t>(at + 46u),
                                   base.begin() + static_cast<std::ptrdiff_t>(at + 46u + name_size));
            const std::size_t data = local + 30u + get<std::uint16_t>(base, local + 26u) + get<std::uint16_t>(base, local + 28u);
            check(data + packed <= base.size(), "the base APK is damaged");
            if (!name.ends_with("/") && name != "assets/bundled.txt") {
                out.entry(name, method, crc, size, Bytes(base.begin() + static_cast<std::ptrdiff_t>(data),
                                                         base.begin() + static_cast<std::ptrdiff_t>(data + packed)));
                if (name.starts_with("assets/") && !name.starts_with("assets/licenses/")) bundled.push_back(name.substr(7u));
            }
            at += 46u + name_size + get<std::uint16_t>(base, at + 30u) + get<std::uint16_t>(base, at + 32u);
        }
        for (const auto &[name, library] : libraries) {
            const Bytes data = read_file(library);
            // The compressor counts in ints.
            out.whole("lib/arm64-v8a/lib" + name + ".so", data, data.size() < (1u << 30u));
        }
        for (const fs::path &folder : assets) {
            std::vector<fs::path> files;
            if (fs::is_directory(folder))
                for (const auto &found : fs::recursive_directory_iterator(folder, fs::directory_options::follow_directory_symlink))
                    if (found.is_regular_file()) files.push_back(found.path());
            std::sort(files.begin(), files.end());
            for (const fs::path &file : files) {
                const std::string name = utf8(file.lexically_relative(folder));
                out.whole("assets/" + name, read_file(file));
                bundled.push_back(name);
            }
        }
        std::sort(bundled.begin(), bundled.end());
        Bytes list;
        for (const std::string &name : bundled) {
            list.insert(list.end(), name.begin(), name.end());
            list.push_back('\n');
        }
        out.whole("assets/bundled.txt", list);
        if (!disc.empty()) out.stored_file("assets/disc.iso", disc);
        out.finish(signer);
    }
    fs::rename(partial, plain[1]);
    std::cout << "wrote " << utf8(plain[1]) << " (" << fs::file_size(plain[1]) / 1000000u << " MB)\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    try {
        return run(std::vector<fs::path>(argv + 1, argv + argc));
    } catch (const std::exception &error) {
        std::cerr << "apk_pack: " << error.what() << "\n";
        return 1;
    }
}
