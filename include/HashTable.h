#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include "HistoryTree.h"

namespace BrowserDS {

inline std::string extractDomain(const std::string& url) {
    if (url.empty()) return "unknown";
    std::string clean = url;
    size_t proto = clean.find("://");
    if (proto != std::string::npos) {
        clean = clean.substr(proto + 3);
    }
    size_t slash = clean.find('/');
    if (slash != std::string::npos) {
        clean = clean.substr(0, slash);
    }
    size_t colon = clean.find(':');
    if (colon != std::string::npos) {
        clean = clean.substr(0, colon);
    }
    // Remove "www." prefix if present for cleaner domain grouping
    if (clean.rfind("www.", 0) == 0) {
        clean = clean.substr(4);
    }
    std::transform(clean.begin(), clean.end(), clean.begin(), ::tolower);
    return clean.empty() ? "local" : clean;
}

inline std::string inferCategory(const std::string& domain) {
    if (domain.find("google") != std::string::npos || domain.find("bing") != std::string::npos || domain.find("duckduckgo") != std::string::npos)
        return "Search & Portals";
    if (domain.find("github") != std::string::npos || domain.find("stackoverflow") != std::string::npos || domain.find("gitlab") != std::string::npos || domain.find("developer") != std::string::npos)
        return "Development & Tech";
    if (domain.find("wikipedia") != std::string::npos || domain.find("archive") != std::string::npos || domain.find("arxiv") != std::string::npos)
        return "Reference & Knowledge";
    if (domain.find("youtube") != std::string::npos || domain.find("twitch") != std::string::npos || domain.find("netflix") != std::string::npos || domain.find("spotify") != std::string::npos)
        return "Media & Streaming";
    if (domain.find("reddit") != std::string::npos || domain.find("twitter") != std::string::npos || domain.find("x.com") != std::string::npos || domain.find("linkedin") != std::string::npos)
        return "Social & Community";
    if (domain.find("news") != std::string::npos || domain.find("cnn") != std::string::npos || domain.find("bbc") != std::string::npos || domain.find("nytimes") != std::string::npos)
        return "News & Publications";
    return "Web & Utilities";
}

struct DomainEntry {
    std::string domain;
    int visitCount;
    std::string firstVisited;
    std::string lastVisited;
    std::string category;
    std::vector<std::string> sampleUrls;

    DomainEntry(const std::string& dom, const std::string& url, const std::string& ts)
        : domain(dom), visitCount(1), firstVisited(ts), lastVisited(ts), category(inferCategory(dom)) {
        if (!url.empty()) sampleUrls.push_back(url);
    }
};

class HashTable {
public:
    static const size_t M = 101; // Strict constraint: M = 101 Separate Chaining

private:
    std::vector<std::vector<DomainEntry>> buckets;
    size_t totalElements;

public:
    HashTable() : buckets(M), totalElements(0) {}

    // Polynomial rolling hash function (djb2 variation mod 101)
    size_t hashFunction(const std::string& key) const {
        unsigned long long hash = 5381;
        for (char c : key) {
            hash = ((hash << 5) + hash) + static_cast<unsigned char>(c); // hash * 33 + c
        }
        return static_cast<size_t>(hash % M);
    }

    void insertOrUpdate(const std::string& rawUrl, const std::string& timestamp = "") {
        std::string domain = extractDomain(rawUrl);
        if (domain.empty() || domain == "about:blank") return;

        std::string ts = timestamp.empty() ? getCurrentIsoTime() : timestamp;
        size_t bucketIdx = hashFunction(domain);

        auto& chain = buckets[bucketIdx];
        for (auto& item : chain) {
            if (item.domain == domain) {
                item.visitCount++;
                item.lastVisited = ts;
                if (std::find(item.sampleUrls.begin(), item.sampleUrls.end(), rawUrl) == item.sampleUrls.end()) {
                    if (item.sampleUrls.size() < 10) {
                        item.sampleUrls.push_back(rawUrl);
                    }
                }
                return;
            }
        }

        // New domain insert
        chain.emplace_back(domain, rawUrl, ts);
        totalElements++;
    }

    DomainEntry* find(const std::string& domain) {
        size_t bucketIdx = hashFunction(domain);
        auto& chain = buckets[bucketIdx];
        for (auto& item : chain) {
            if (item.domain == domain) {
                return &item;
            }
        }
        return nullptr;
    }

    bool remove(const std::string& domain) {
        size_t bucketIdx = hashFunction(domain);
        auto& chain = buckets[bucketIdx];
        for (auto it = chain.begin(); it != chain.end(); ++it) {
            if (it->domain == domain) {
                chain.erase(it);
                totalElements--;
                return true;
            }
        }
        return false;
    }

    void clear() {
        for (auto& b : buckets) {
            b.clear();
        }
        totalElements = 0;
    }

    size_t size() const { return totalElements; }
    size_t capacity() const { return M; }

    double getLoadFactor() const {
        return static_cast<double>(totalElements) / static_cast<double>(M);
    }

    size_t getMaxChainLength() const {
        size_t maxLen = 0;
        for (const auto& b : buckets) {
            if (b.size() > maxLen) maxLen = b.size();
        }
        return maxLen;
    }

    size_t getCollisionCount() const {
        size_t collisions = 0;
        for (const auto& b : buckets) {
            if (b.size() > 1) {
                collisions += (b.size() - 1);
            }
        }
        return collisions;
    }

    size_t getEmptyBucketCount() const {
        size_t emptyCount = 0;
        for (const auto& b : buckets) {
            if (b.empty()) emptyCount++;
        }
        return emptyCount;
    }

    std::string toJson(bool includeEmptyBuckets = true) const {
        std::ostringstream ss;
        ss << "{"
           << "\"M\":" << M << ","
           << "\"totalElements\":" << totalElements << ","
           << "\"loadFactor\":" << std::fixed << std::setprecision(4) << getLoadFactor() << ","
           << "\"maxChainLength\":" << getMaxChainLength() << ","
           << "\"collisionCount\":" << getCollisionCount() << ","
           << "\"emptyBuckets\":" << getEmptyBucketCount() << ","
           << "\"buckets\":[";

        bool firstBucket = true;
        for (size_t i = 0; i < M; ++i) {
            if (!includeEmptyBuckets && buckets[i].empty()) continue;
            if (!firstBucket) ss << ",";
            firstBucket = false;

            ss << "{"
               << "\"bucketIndex\":" << i << ","
               << "\"chainLength\":" << buckets[i].size() << ","
               << "\"hasCollision\":" << (buckets[i].size() > 1 ? "true" : "false") << ","
               << "\"entries\":[";

            for (size_t j = 0; j < buckets[i].size(); ++j) {
                if (j > 0) ss << ",";
                const auto& item = buckets[i][j];
                ss << "{"
                   << "\"domain\":\"" << escapeJson(item.domain) << "\","
                   << "\"visitCount\":" << item.visitCount << ","
                   << "\"category\":\"" << escapeJson(item.category) << "\","
                   << "\"firstVisited\":\"" << escapeJson(item.firstVisited) << "\","
                   << "\"lastVisited\":\"" << escapeJson(item.lastVisited) << "\","
                   << "\"chainDepth\":" << j
                   << "}";
            }
            ss << "]}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
