#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <sstream>
#include <algorithm>
#include "HistoryTree.h"

namespace BrowserDS {

// -------------------------------------------------------------
// 1. PHISHING WEBSITE DETECTION (SEPARATE CHAINING HASH TABLE M=101)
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
        seedDefaultBlocklist();
    }

    void insert(const std::string& domain, const std::string& category, const std::string& reason) {
        std::string clean = toLowerClean(domain);
        std::string norm = normalizeHomograph(clean);
        size_t idx = hashFunction(norm);

        for (const auto& entry : buckets[idx]) {
            if (entry.domain == clean) return;
        }
        buckets[idx].push_back({clean, norm, category, reason});
        totalEntries++;
    }

    void seedDefaultBlocklist() {
        insert("g00gle-login.com", "Credential Harvesting", "Spoofed homograph domain impersonating Google Sign-In");
        insert("paypa1-secure.com", "Financial Phishing", "Homograph domain impersonating PayPal Security");
        insert("faceb00k-verify.net", "Social Credential Theft", "Spoofed lookalike domain impersonating Facebook");
        insert("github-auth-alert.com", "Developer Phishing", "Fake GitHub 2FA / OAuth alert domain");
        insert("free-nitro-claim.xyz", "Scam / Bait", "Known malicious giveaway bait domain");
        insert("sbi-kyc-update.in", "Banking Phishing", "Fake KYC update portal targeting banking credentials");
        insert("bank-verify-login.com", "Banking Phishing", "Generic banking credential harvesting domain");
        insert("micros0ft-support.net", "Tech Support Scam", "Homograph impersonation of Microsoft Support");
        insert("phishing-demo.test", "Security Test", "Built-in phishing detection test domain");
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

        // 1. O(1) average lookup in normalized Separate Chaining bucket
        for (const auto& entry : buckets[bucketIdx]) {
            if (entry.domain == dom || entry.normalizedDomain == norm) {
                res.isPhishing = true;
                res.matchedRule = entry.domain;
                res.reason = entry.reason;
                recordBlock(dom, res.bucketIndex, res.reason);
                return res;
            }
        }

        // 2. Check parent domain suffixes in O(1) per label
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

        // 3. Heuristic spoof check for lookalike brand impersonation with phishing keywords
        static const std::vector<std::string> protectedBrands = {"google", "paypal", "facebook", "microsoft", "github", "sbi"};
        static const std::vector<std::string> officialDomains = {"google.com", "paypal.com", "facebook.com", "microsoft.com", "github.com", "sbi.co.in", "onlinesbi.sbi"};
        static const std::vector<std::string> lureKeywords = {"login", "verify", "secure", "kyc", "update", "auth", "support", "claim"};

        bool isOfficial = false;
        for (const auto& off : officialDomains) {
            if (dom == off || (dom.size() > off.size() && dom.compare(dom.size() - off.size(), off.size(), off) == 0 && dom[dom.size() - off.size() - 1] == '.')) {
                isOfficial = true;
                break;
            }
        }

        if (!isOfficial) {
            for (const auto& brand : protectedBrands) {
                if (norm.find(brand) != std::string::npos) {
                    for (const auto& lure : lureKeywords) {
                        if (norm.find(lure) != std::string::npos) {
                            res.isPhishing = true;
                            res.matchedRule = brand + " + " + lure;
                            res.reason = "Heuristic homograph/lure match impersonating '" + brand + "'";
                            recordBlock(dom, res.bucketIndex, res.reason);
                            return res;
                        }
                    }
                }
            }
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
        for (size_t i = 0; i < M; ++i) {
            for (const auto& e : buckets[i]) {
                if (!first) ss << ",";
                first = false;
                ss << "{"
                   << "\"domain\":\"" << escapeJson(e.domain) << "\","
                   << "\"bucket\":" << i << ","
                   << "\"category\":\"" << escapeJson(e.category) << "\""
                   << "}";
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
// 2. TRACKER DETECTION & BLOCKING (PREFIX TRIE)
// -------------------------------------------------------------
struct TrackerTrieNode {
    char ch;
    bool isEnd;
    std::unordered_map<char, std::shared_ptr<TrackerTrieNode>> children;

    TrackerTrieNode(char c = '\0') : ch(c), isEnd(false) {}
};

struct TrackerBlockEvent {
    std::string trackerDomain;
    std::string sourceSite;
    std::string timestamp;
};

class TrackerTrie {
private:
    std::shared_ptr<TrackerTrieNode> root;
    size_t totalDomains;
    std::vector<std::string> seededDomains;

    void dumpNodeJson(std::shared_ptr<TrackerTrieNode> node, std::ostringstream& ss, int depth, int maxDepth = 4) const {
        if (!node) return;
        ss << "{"
           << "\"char\":\"" << (node->ch == '\0' ? "ROOT" : std::string(1, node->ch)) << "\","
           << "\"isEnd\":" << (node->isEnd ? "true" : "false") << ","
           << "\"children\":[";
        if (depth < maxDepth) {
            bool first = true;
            for (const auto& pair : node->children) {
                if (!first) ss << ",";
                first = false;
                dumpNodeJson(pair.second, ss, depth + 1, maxDepth);
            }
        }
        ss << "]}";
    }

public:
    TrackerTrie() : root(std::make_shared<TrackerTrieNode>()), totalDomains(0) {
        seedDefaultTrackers();
    }

    void insert(const std::string& domain) {
        if (domain.empty()) return;
        std::string lower = domain;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

        auto curr = root;
        for (char c : lower) {
            if (curr->children.find(c) == curr->children.end()) {
                curr->children[c] = std::make_shared<TrackerTrieNode>(c);
            }
            curr = curr->children[c];
        }
        if (!curr->isEnd) {
            curr->isEnd = true;
            totalDomains++;
            seededDomains.push_back(lower);
        }
    }

    void seedDefaultTrackers() {
        static const std::vector<std::string> trackers = {
            "doubleclick.net",
            "googlesyndication.com",
            "google-analytics.com",
            "googletagmanager.com",
            "connect.facebook.net",
            "ads.twitter.com",
            "adservice.google.com",
            "track.hubspot.com",
            "pixel.advertising.com",
            "hotjar.com",
            "mixpanel.com",
            "segment.io",
            "scorecardresearch.com"
        };
        for (const auto& t : trackers) {
            insert(t);
        }
    }

    bool containsExact(const std::string& domain) const {
        if (domain.empty()) return false;
        std::string lower = domain;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

        auto curr = root;
        for (char c : lower) {
            auto it = curr->children.find(c);
            if (it == curr->children.end()) return false;
            curr = it->second;
        }
        return curr->isEnd;
    }

    // Matches exact domain or any parent suffix (e.g. stats.g.doubleclick.net -> doubleclick.net)
    std::string matchDomain(const std::string& host) const {
        if (host.empty()) return "";
        std::string lower = host;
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
    const std::vector<std::string>& getDomains() const { return seededDomains; }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"totalWords\":" << totalDomains << ","
           << "\"domains\":[";
        for (size_t i = 0; i < seededDomains.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "\"" << escapeJson(seededDomains[i]) << "\"";
        }
        ss << "],\"tree\":";
        dumpNodeJson(root, ss, 0, 4);
        ss << "}";
        return ss.str();
    }
};

} // namespace BrowserDS
