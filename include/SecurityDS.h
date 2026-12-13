#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <fstream>
#include <cstdio>
#include <cstdint>
#include "HistoryTree.h"

namespace BrowserDS {

// -------------------------------------------------------------
// PURE C++17 SHA-256 HELPER (ZERO EXTERNAL LIBRARIES)
// -------------------------------------------------------------
inline std::string sha256Hex(const std::string& input) {
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    auto rotr = [](uint32_t x, uint32_t n) -> uint32_t { return (x >> n) | (x << (32 - n)); };

    uint32_t h[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };

    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bitLen = static_cast<uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) {
        msg.push_back(0x00);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF));
    }

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t w[64] = {0};
        for (int i = 0; i < 16; ++i) {
            size_t j = chunk + i * 4;
            w[i] = (static_cast<uint32_t>(msg[j]) << 24) |
                   (static_cast<uint32_t>(msg[j + 1]) << 16) |
                   (static_cast<uint32_t>(msg[j + 2]) << 8) |
                   static_cast<uint32_t>(msg[j + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;

            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }

        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::ostringstream ss;
    for (int i = 0; i < 8; ++i) {
        ss << std::hex << std::setw(8) << std::setfill('0') << h[i];
    }
    return ss.str();
}

// -------------------------------------------------------------
// 1. REAL LIVE PHISHING DETECTION (OpenPhish -> HashTable M=101)
// -------------------------------------------------------------
struct PhishingEntry {
    std::string domain;
    std::string normalizedDomain;
    std::string category;
    std::string reason;
};

struct PhishingCheckResult {
    bool isPhishing;
    std::string domain;
    std::string matchedRule;
    int bucketIndex;
    std::string reason;
};

struct PhishingBlockEvent {
    std::string domain;
    int bucketIndex;
    std::string reason;
    std::string timestamp;
};

class PhishingHashTable {
public:
    static const size_t M = 101;

private:
    std::vector<std::vector<PhishingEntry>> buckets;
    std::vector<std::string> sampleFeedUrls;
    size_t totalEntries;
    int blockedAttempts;
    std::vector<PhishingBlockEvent> recentBlocks;

    static std::string toLowerClean(const std::string& raw) {
        std::string s = raw;
        std::transform(s.begin(), s.end(), s.begin(), ::tolower);
        if (s.rfind("www.", 0) == 0) s = s.substr(4);
        return s;
    }

public:
    static std::string normalizeHomograph(const std::string& domain) {
        std::string out;
        out.reserve(domain.size());
        for (char c : domain) {
            char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            switch (lc) {
                case '0': out.push_back('o'); break;
                case '1': out.push_back('l'); break;
                case '3': out.push_back('e'); break;
                case '5': out.push_back('s'); break;
                case '@': out.push_back('a'); break;
                default: out.push_back(lc); break;
            }
        }
        return out;
    }

    size_t hashFunction(const std::string& key) const {
        unsigned long long hash = 5381;
        for (char c : key) {
            hash = ((hash << 5) + hash) + static_cast<unsigned char>(c);
        }
        return static_cast<size_t>(hash % M);
    }

    PhishingHashTable() : buckets(M), totalEntries(0), blockedAttempts(0) {
        insert("testsafebrowsing.appspot.com", "Safe Browsing Test", "Google Safe Browsing phishing test domain");
    }

    void insert(const std::string& domain, const std::string& category, const std::string& reason, const std::string& fullUrl = "") {
        std::string clean = toLowerClean(domain);
        if (clean.empty() || clean == "unknown" || clean == "local") return;
        std::string norm = normalizeHomograph(clean);
        size_t idx = hashFunction(norm);

        for (const auto& entry : buckets[idx]) {
            if (entry.domain == clean) return;
        }
        buckets[idx].push_back({clean, norm, category, reason});
        totalEntries++;
        if (!fullUrl.empty() && sampleFeedUrls.size() < 50) {
            sampleFeedUrls.push_back(fullUrl);
        }
    }

    static std::string fetchUrlWithCurl(const std::string& feedUrl) {
        std::string cmd = "curl.exe -sL --max-time 8 \"" + feedUrl + "\"";
        std::string body;
        FILE* pipe = _popen(cmd.c_str(), "rb");
        if (pipe) {
            char buf[8192];
            size_t n = 0;
            while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
                body.append(buf, n);
                if (body.size() > 2 * 1024 * 1024) break;
            }
            _pclose(pipe);
        }
        return body;
    }

    void parseAndInsertFeedText(const std::string& feedText) {
        std::istringstream iss(feedText);
        std::string line;
        while (std::getline(iss, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                line.pop_back();
            }
            if (line.rfind("http://", 0) != 0 && line.rfind("https://", 0) != 0) continue;
            std::string dom = extractDomain(line);
            if (!dom.empty() && dom != "unknown" && dom != "local") {
                insert(dom, "OpenPhish", "Live OpenPhish Threat Intelligence feed", line);
            }
        }
    }

    bool loadFromCacheFile(const std::string& cachePath = "data/openphish_cache.txt") {
        std::ifstream in(cachePath);
        if (!in.is_open()) return false;
        std::stringstream ss;
        ss << in.rdbuf();
        std::string content = ss.str();
        in.close();
        if (content.empty()) return false;
        parseAndInsertFeedText(content);
        return true;
    }

    void loadOpenPhishFeed(const std::string& cachePath = "data/openphish_cache.txt") {
        std::string feed = fetchUrlWithCurl("https://raw.githubusercontent.com/openphish/public_feed/refs/heads/main/feed.txt");
        if (feed.find("http") == std::string::npos) {
            feed = fetchUrlWithCurl("https://openphish.com/feed.txt");
        }
        if (feed.find("http") != std::string::npos) {
            std::ofstream out(cachePath, std::ios::binary);
            if (out.is_open()) {
                out << feed;
                out.close();
            }
            parseAndInsertFeedText(feed);
        } else {
            loadFromCacheFile(cachePath);
        }
    }

    std::string getSamplePhishingUrl() const {
        if (!sampleFeedUrls.empty()) {
            return sampleFeedUrls[0];
        }
        return "https://testsafebrowsing.appspot.com/s/phishing.html";
    }

    PhishingCheckResult checkUrl(const std::string& url) {
        PhishingCheckResult res{false, "", "", -1, ""};
        if (url.empty() || url == "about:blank") return res;

        std::string dom = extractDomain(url);
        res.domain = dom;
        if (dom.empty() || dom == "about:blank" || dom == "local") return res;

        std::string norm = normalizeHomograph(dom);
        size_t bucketIdx = hashFunction(norm);
        res.bucketIndex = static_cast<int>(bucketIdx);

        for (const auto& entry : buckets[bucketIdx]) {
            if (entry.domain == dom || entry.normalizedDomain == norm) {
                res.isPhishing = true;
                res.matchedRule = entry.domain;
                res.reason = entry.reason;
                recordBlock(dom, res.bucketIndex, res.reason);
                return res;
            }
        }

        size_t dot = norm.find('.');
        while (dot != std::string::npos) {
            std::string subNorm = norm.substr(dot + 1);
            size_t subBucket = hashFunction(subNorm);
            for (const auto& entry : buckets[subBucket]) {
                if (entry.normalizedDomain == subNorm) {
                    res.isPhishing = true;
                    res.bucketIndex = static_cast<int>(subBucket);
                    res.matchedRule = entry.domain;
                    res.reason = entry.reason;
                    recordBlock(dom, res.bucketIndex, res.reason);
                    return res;
                }
            }
            dot = norm.find('.', dot + 1);
        }

        return res;
    }

    void recordBlock(const std::string& dom, int bucketIdx, const std::string& reason) {
        blockedAttempts++;
        recentBlocks.insert(recentBlocks.begin(), {dom, bucketIdx, reason, getCurrentIsoTime()});
        if (recentBlocks.size() > 15) recentBlocks.resize(15);
    }

    size_t size() const { return totalEntries; }
    int getBlockedAttempts() const { return blockedAttempts; }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"M\":" << M << ","
           << "\"totalEntries\":" << totalEntries << ","
           << "\"blockedAttempts\":" << blockedAttempts << ","
           << "\"domains\":[";
        bool first = true;
        size_t emitted = 0;
        for (size_t i = 0; i < M && emitted < 40; ++i) {
            for (const auto& e : buckets[i]) {
                if (emitted >= 40) break;
                if (!first) ss << ",";
                first = false;
                ss << "{"
                   << "\"domain\":\"" << escapeJson(e.domain) << "\","
                   << "\"bucket\":" << i << ","
                   << "\"category\":\"" << escapeJson(e.category) << "\""
                   << "}";
                emitted++;
            }
        }
        ss << "],\"recentBlocks\":[";
        for (size_t i = 0; i < recentBlocks.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "{"
               << "\"domain\":\"" << escapeJson(recentBlocks[i].domain) << "\","
               << "\"bucketIndex\":" << recentBlocks[i].bucketIndex << ","
               << "\"reason\":\"" << escapeJson(recentBlocks[i].reason) << "\","
               << "\"timestamp\":\"" << escapeJson(recentBlocks[i].timestamp) << "\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// 2. BYTE-LEVEL MALWARE SCANNER (SHA-256 + MAGIC BYTES + EICAR)
// -------------------------------------------------------------
struct MalwareScanResult {
    bool isDangerous;
    std::string sha256;
    std::string reason;
};

class MalwareScanner {
private:
    std::unordered_set<std::string> malwareHashes;

    static std::string getDangerousExtension(const std::string& filename) {
        std::string lower = filename;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        size_t q = lower.find('?');
        if (q != std::string::npos) lower = lower.substr(0, q);

        static const std::vector<std::string> dangerous = {".exe", ".bat", ".ps1", ".vbs", ".com"};
        for (const auto& ext : dangerous) {
            if (lower.size() >= ext.size() &&
                lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0) {
                return ext;
            }
        }
        return "";
    }

public:
    MalwareScanner() {
        // Official EICAR standard anti-virus test signature SHA-256 (stored as hash only)
        malwareHashes.insert("275a021bbfb6489e54d471899f7db9d1663fc695ec2fe2a2c4538aabf651fd0f");
    }

    MalwareScanResult scanBytes(const std::string& bytes, const std::string& filename) const {
        MalwareScanResult res{false, "", ""};
        if (!bytes.empty()) {
            res.sha256 = sha256Hex(bytes);
            std::string shortHash = res.sha256.substr(0, 12);

            // (a) SHA-256 signature lookup
            if (malwareHashes.find(res.sha256) != malwareHashes.end()) {
                res.isDangerous = true;
                res.reason = "Malware signature match (EICAR SHA-256: " + shortHash + "...)";
                return res;
            }

            // (b) Executable magic bytes: PE/MZ (0x4D 0x5A) or ELF (0x7F 'E' 'L' 'F')
            if (bytes.size() >= 2 &&
                static_cast<unsigned char>(bytes[0]) == 0x4D &&
                static_cast<unsigned char>(bytes[1]) == 0x5A) {
                res.isDangerous = true;
                res.reason = "PE/MZ executable magic bytes (0x4D 0x5A) [SHA256: " + shortHash + "...]";
                return res;
            }
            if (bytes.size() >= 4 &&
                static_cast<unsigned char>(bytes[0]) == 0x7F &&
                bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F') {
                res.isDangerous = true;
                res.reason = "ELF executable magic bytes (0x7F ELF) [SHA256: " + shortHash + "...]";
                return res;
            }
        }

        // (c) Risky executable/script file extensions
        std::string ext = getDangerousExtension(filename);
        if (!ext.empty()) {
            res.isDangerous = true;
            res.reason = "Executable/script extension (" + ext + ") blocked by Download Protection";
            if (!res.sha256.empty()) {
                res.reason += " [SHA256: " + res.sha256.substr(0, 12) + "...]";
            }
            return res;
        }

        return res;
    }
};

// -------------------------------------------------------------
// 3. TRACKER DETECTION & BLOCKING (ARENA PREFIX TRIE, ZERO RAW PTRS)
// -------------------------------------------------------------
struct TrackerTrieNode {
    char ch;
    bool isEnd;
    std::unordered_map<char, int32_t> children;

    TrackerTrieNode(char c = '\0') : ch(c), isEnd(false) {}
};

struct TrackerBlockEvent {
    std::string trackerDomain;
    std::string sourceSite;
    std::string timestamp;
};

class TrackerTrie {
private:
    std::vector<TrackerTrieNode> arena;
    size_t totalDomains;
    std::vector<std::string> seededDomains;

    bool isValidIdx(int32_t idx) const {
        return idx >= 0 && static_cast<size_t>(idx) < arena.size();
    }

    // Iterative JSON serializer using explicit std::vector stack
    void dumpNodeJson(int32_t rootIdx, std::ostringstream& ss, int maxDepth = 4) const {
        if (!isValidIdx(rootIdx)) {
            ss << "{}";
            return;
        }
        struct Frame {
            int32_t idx;
            int depth;
            size_t childCursor;
            bool opened;
            std::vector<int32_t> childList;
        };
        std::vector<Frame> stack;
        stack.push_back({rootIdx, 0, 0, false, {}});

        while (!stack.empty()) {
            Frame& top = stack.back();
            if (!isValidIdx(top.idx)) {
                stack.pop_back();
                continue;
            }
            const auto& node = arena[top.idx];
            if (!top.opened) {
                top.opened = true;
                if (top.depth < maxDepth) {
                    top.childList.reserve(node.children.size());
                    for (const auto& pair : node.children) {
                        top.childList.push_back(pair.second);
                    }
                }
                ss << "{"
                   << "\"char\":\"" << (node.ch == '\0' ? "ROOT" : std::string(1, node.ch)) << "\","
                   << "\"isEnd\":" << (node.isEnd ? "true" : "false") << ","
                   << "\"children\":[";
            }
            if (top.childCursor < top.childList.size()) {
                if (top.childCursor > 0) ss << ",";
                int32_t cIdx = top.childList[top.childCursor++];
                int d = top.depth + 1;
                stack.push_back({cIdx, d, 0, false, {}});
            } else {
                ss << "]}";
                stack.pop_back();
            }
        }
    }

public:
    TrackerTrie() : totalDomains(0) {
        arena.reserve(512);
        arena.emplace_back('\0'); // index 0 = ROOT
        seedDefaultTrackers();
    }

    void insert(const std::string& domain) {
        if (domain.empty()) return;
        std::string lower = boundUrl(domain);
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

        int32_t curr = 0;
        for (char c : lower) {
            if (!isValidIdx(curr)) return;
            auto it = arena[curr].children.find(c);
            if (it == arena[curr].children.end()) {
                if (arena.size() >= MAX_TRIE_NODES) return;
                int32_t newIdx = static_cast<int32_t>(arena.size());
                arena.emplace_back(c);
                arena[curr].children[c] = newIdx;
                curr = newIdx;
            } else {
                curr = it->second;
            }
        }
        if (isValidIdx(curr) && !arena[curr].isEnd) {
            arena[curr].isEnd = true;
            totalDomains++;
            seededDomains.push_back(lower);
        }
    }

    void seedDefaultTrackers() {
        static const std::vector<std::string> trackers = {
            "googletagmanager.com",
            "google-analytics.com",
            "doubleclick.net",
            "googlesyndication.com",
            "connect.facebook.net",
            "bat.bing.com",
            "clarity.ms",
            "hotjar.com",
            "mixpanel.com",
            "segment.io",
            "scorecardresearch.com",
            "ads.twitter.com",
            "analytics.tiktok.com",
            "adservice.google.com",
            "taboola.com",
            "outbrain.com",
            "criteo.com"
        };
        for (const auto& t : trackers) {
            insert(t);
        }
    }

    bool containsExact(const std::string& domain) const {
        if (domain.empty()) return false;
        std::string lower = boundUrl(domain);
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

        int32_t curr = 0;
        for (char c : lower) {
            if (!isValidIdx(curr)) return false;
            auto it = arena[curr].children.find(c);
            if (it == arena[curr].children.end()) return false;
            curr = it->second;
        }
        return isValidIdx(curr) && arena[curr].isEnd;
    }

    std::string matchDomain(const std::string& host) const {
        if (host.empty()) return "";
        std::string lower = boundUrl(host);
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower.rfind("www.", 0) == 0) lower = lower.substr(4);

        if (containsExact(lower)) return lower;
        size_t dot = lower.find('.');
        while (dot != std::string::npos) {
            std::string sub = lower.substr(dot + 1);
            if (containsExact(sub)) return sub;
            dot = lower.find('.', dot + 1);
        }
        return "";
    }

    size_t size() const { return totalDomains; }
    size_t nodeCount() const { return arena.size(); }
    const std::vector<std::string>& getDomains() const { return seededDomains; }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"totalWords\":" << totalDomains << ","
           << "\"arenaNodes\":" << arena.size() << ","
           << "\"maxNodes\":" << MAX_TRIE_NODES << ","
           << "\"domains\":[";
        for (size_t i = 0; i < seededDomains.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "\"" << escapeJson(seededDomains[i]) << "\"";
        }
        ss << "],\"tree\":";
        dumpNodeJson(0, ss, 4);
        ss << "}";
        return ss.str();
    }
};

} // namespace BrowserDS
