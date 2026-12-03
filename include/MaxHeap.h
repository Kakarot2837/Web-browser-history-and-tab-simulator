#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include <unordered_map>
#include "HistoryTree.h"
#include "HashTable.h"

namespace BrowserDS {

struct SiteNode {
    std::string domain;
    std::string title;
    int visitCount;
    std::string lastVisited;
    std::string category;

    SiteNode(const std::string& dom, const std::string& t = "", int count = 1, const std::string& ts = "")
        : domain(dom), title(t.empty() ? dom : t), visitCount(count),
          lastVisited(ts.empty() ? getCurrentIsoTime() : ts), category(inferCategory(dom)) {}
};

class MaxHeap {
private:
    std::vector<SiteNode> heap;
    // Map domain -> index in heap for O(log N) lookup and update
    std::unordered_map<std::string, size_t> domainIndex;

    void swapNodes(size_t i, size_t j) {
        domainIndex[heap[i].domain] = j;
        domainIndex[heap[j].domain] = i;
        std::swap(heap[i], heap[j]);
    }

    void heapifyUp(size_t index) {
        while (index > 0) {
            size_t parent = (index - 1) / 2;
            if (heap[index].visitCount > heap[parent].visitCount) {
                swapNodes(index, parent);
                index = parent;
            } else {
                break;
            }
        }
    }

    void heapifyDown(size_t index) {
        size_t size = heap.size();
        while (index < size) {
            size_t largest = index;
            size_t left = 2 * index + 1;
            size_t right = 2 * index + 2;

            if (left < size && heap[left].visitCount > heap[largest].visitCount) {
                largest = left;
            }
            if (right < size && heap[right].visitCount > heap[largest].visitCount) {
                largest = right;
            }

            if (largest != index) {
                swapNodes(index, largest);
                index = largest;
            } else {
                break;
            }
        }
    }

public:
    MaxHeap() {}

    void insertOrUpdate(const std::string& rawUrl, const std::string& title = "", int delta = 1, const std::string& ts = "") {
        std::string domain = extractDomain(rawUrl);
        if (domain.empty() || domain == "about:blank") return;

        std::string timestamp = ts.empty() ? getCurrentIsoTime() : ts;
        std::string siteTitle = title.empty() ? domain : title;

        auto it = domainIndex.find(domain);
        if (it != domainIndex.end()) {
            size_t idx = it->second;
            heap[idx].visitCount += delta;
            heap[idx].lastVisited = timestamp;
            if (!title.empty() && title != "New Tab") {
                heap[idx].title = title;
            }
            heapifyUp(idx);
            heapifyDown(idx);
        } else {
            SiteNode newNode(domain, siteTitle, delta, timestamp);
            heap.push_back(newNode);
            size_t idx = heap.size() - 1;
            domainIndex[domain] = idx;
            heapifyUp(idx);
        }
    }

    bool empty() const { return heap.empty(); }
    size_t size() const { return heap.size(); }

    SiteNode peek() const {
        if (heap.empty()) return SiteNode("none", "none", 0);
        return heap[0];
    }

    SiteNode extractMax() {
        if (heap.empty()) return SiteNode("none", "none", 0);
        SiteNode top = heap[0];
        domainIndex.erase(top.domain);

        if (heap.size() == 1) {
            heap.pop_back();
        } else {
            heap[0] = heap.back();
            heap.pop_back();
            domainIndex[heap[0].domain] = 0;
            heapifyDown(0);
        }
        return top;
    }

    std::vector<SiteNode> getTopK(size_t k) const {
        // Clone heap to extract top K without modifying internal state
        MaxHeap temp = *this;
        std::vector<SiteNode> result;
        for (size_t i = 0; i < k && !temp.empty(); ++i) {
            result.push_back(temp.extractMax());
        }
        return result;
    }

    void clear() {
        heap.clear();
        domainIndex.clear();
    }

    std::string toJson(size_t topK = 10) const {
        std::ostringstream ss;
        ss << "{"
           << "\"size\":" << heap.size() << ","
           << "\"maxCapacity\":" << heap.capacity() << ","
           << "\"heapArray\":[";

        for (size_t i = 0; i < heap.size(); ++i) {
            if (i > 0) ss << ",";
            size_t left = 2 * i + 1;
            size_t right = 2 * i + 2;
            int parent = (i > 0) ? static_cast<int>((i - 1) / 2) : -1;

            ss << "{"
               << "\"index\":" << i << ","
               << "\"domain\":\"" << escapeJson(heap[i].domain) << "\","
               << "\"title\":\"" << escapeJson(heap[i].title) << "\","
               << "\"visitCount\":" << heap[i].visitCount << ","
               << "\"category\":\"" << escapeJson(heap[i].category) << "\","
               << "\"lastVisited\":\"" << escapeJson(heap[i].lastVisited) << "\","
               << "\"parent\":" << parent << ","
               << "\"leftChild\":" << (left < heap.size() ? static_cast<int>(left) : -1) << ","
               << "\"rightChild\":" << (right < heap.size() ? static_cast<int>(right) : -1)
               << "}";
        }
        ss << "],";

        // Top K list
        auto topList = getTopK(topK);
        ss << "\"topSites\":[";
        for (size_t i = 0; i < topList.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "{"
               << "\"rank\":" << (i + 1) << ","
               << "\"domain\":\"" << escapeJson(topList[i].domain) << "\","
               << "\"title\":\"" << escapeJson(topList[i].title) << "\","
               << "\"visitCount\":" << topList[i].visitCount << ","
               << "\"category\":\"" << escapeJson(topList[i].category) << "\","
               << "\"favicon\":\"https://www.google.com/s2/favicons?domain=" << topList[i].domain << "&sz=64\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
