#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <queue>
#include <sstream>
#include <algorithm>
#include "HistoryTree.h"
#include "HashTable.h"

namespace BrowserDS {

struct GraphEdge {
    std::string source;
    std::string target;
    int weight;
};

struct GraphCluster {
    int id;
    std::string label;
    std::string color;
    std::vector<std::string> domains;
    int totalInteractions;
};

class TabGraph {
private:
    // Adjacency list: domain -> { neighbor -> weight }
    std::unordered_map<std::string, std::unordered_map<std::string, int>> adj;
    // Metadata for each node: domain -> visit count, category
    std::unordered_map<std::string, int> nodeWeights;

    static const std::vector<std::string>& getClusterColors() {
        static const std::vector<std::string> colors = {
            "#3B82F6", "#10B981", "#8B5CF6", "#F59E0B", "#EC4899",
            "#06B6D4", "#6366F1", "#14B8A6", "#F97316", "#84CC16"
        };
        return colors;
    }

public:
    TabGraph() {}

    void addNode(const std::string& domain) {
        if (domain.empty() || domain == "about:blank") return;
        if (adj.find(domain) == adj.end()) {
            adj[domain] = {};
        }
        nodeWeights[domain]++;
    }

    void addEdge(const std::string& domA, const std::string& domB, int weight = 1) {
        if (domA.empty() || domB.empty() || domA == domB) return;
        if (domA == "about:blank" || domB == "about:blank") return;

        addNode(domA);
        addNode(domB);

        // Undirected graph: add both ways
        adj[domA][domB] += weight;
        adj[domB][domA] += weight;
    }

    void recordNavigation(const std::string& fromUrl, const std::string& toUrl) {
        std::string domA = extractDomain(fromUrl);
        std::string domB = extractDomain(toUrl);
        addNode(domB);
        if (!domA.empty() && domA != "about:blank" && domA != domB) {
            addEdge(domA, domB, 1);
        }
    }

    // BFS-based Task Clustering Algorithm
    // Explores connected components of related browsing tasks
    std::vector<GraphCluster> getBfsClusters() const {
        std::vector<GraphCluster> clusters;
        std::unordered_set<std::string> visited;
        const auto& colors = getClusterColors();
        int clusterId = 1;

        for (const auto& pair : adj) {
            const std::string& startDomain = pair.first;
            if (visited.find(startDomain) != visited.end()) continue;

            // Run BFS from startDomain
            std::vector<std::string> clusterDomains;
            std::queue<std::string> q;
            q.push(startDomain);
            visited.insert(startDomain);

            int totalInteractions = 0;
            std::unordered_map<std::string, int> categoryCounts;

            while (!q.empty()) {
                std::string curr = q.front();
                q.pop();
                clusterDomains.push_back(curr);

                std::string cat = inferCategory(curr);
                categoryCounts[cat]++;

                auto it = adj.find(curr);
                if (it != adj.end()) {
                    for (const auto& neighborPair : it->second) {
                        const std::string& neighbor = neighborPair.first;
                        int weight = neighborPair.second;
                        totalInteractions += weight;

                        if (visited.find(neighbor) == visited.end()) {
                            visited.insert(neighbor);
                            q.push(neighbor);
                        }
                    }
                }
            }

            // Determine dominant category label
            std::string dominantCat = "Task Group " + std::to_string(clusterId);
            int maxCatCount = 0;
            for (const auto& cp : categoryCounts) {
                if (cp.second > maxCatCount) {
                    maxCatCount = cp.second;
                    dominantCat = cp.first + " Task";
                }
            }

            GraphCluster cluster;
            cluster.id = clusterId;
            cluster.label = dominantCat + " (" + std::to_string(clusterDomains.size()) + " sites)";
            cluster.color = colors[(clusterId - 1) % colors.size()];
            cluster.domains = clusterDomains;
            cluster.totalInteractions = totalInteractions / 2; // undirected edges counted once

            clusters.push_back(cluster);
            clusterId++;
        }

        // Sort clusters by size descending
        std::sort(clusters.begin(), clusters.end(), [](const GraphCluster& a, const GraphCluster& b) {
            return a.domains.size() > b.domains.size();
        });

        return clusters;
    }

    // BFS Shortest Path between two domains
    std::vector<std::string> findShortestPath(const std::string& startDom, const std::string& endDom) const {
        if (adj.find(startDom) == adj.end() || adj.find(endDom) == adj.end()) {
            return {};
        }

        std::unordered_map<std::string, std::string> parent;
        std::unordered_set<std::string> visited;
        std::queue<std::string> q;

        q.push(startDom);
        visited.insert(startDom);
        bool found = false;

        while (!q.empty()) {
            std::string curr = q.front();
            q.pop();

            if (curr == endDom) {
                found = true;
                break;
            }

            auto it = adj.find(curr);
            if (it != adj.end()) {
                for (const auto& neighborPair : it->second) {
                    const std::string& neighbor = neighborPair.first;
                    if (visited.find(neighbor) == visited.end()) {
                        visited.insert(neighbor);
                        parent[neighbor] = curr;
                        q.push(neighbor);
                    }
                }
            }
        }

        if (!found) return {};

        std::vector<std::string> path;
        std::string curr = endDom;
        while (curr != startDom) {
            path.push_back(curr);
            curr = parent[curr];
        }
        path.push_back(startDom);
        std::reverse(path.begin(), path.end());
        return path;
    }

    void clear() {
        adj.clear();
        nodeWeights.clear();
    }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"nodes\":[";

        auto clusters = getBfsClusters();
        // Create lookup: domain -> clusterId and color
        std::unordered_map<std::string, std::pair<int, std::string>> domainClusterMap;
        for (const auto& cl : clusters) {
            for (const auto& d : cl.domains) {
                domainClusterMap[d] = {cl.id, cl.color};
            }
        }

        bool firstNode = true;
        for (const auto& pair : adj) {
            if (!firstNode) ss << ",";
            firstNode = false;
            const std::string& domain = pair.first;
            int weight = 1;
            auto wit = nodeWeights.find(domain);
            if (wit != nodeWeights.end()) weight = wit->second;

            int clusterId = 1;
            std::string color = "#3B82F6";
            auto cit = domainClusterMap.find(domain);
            if (cit != domainClusterMap.end()) {
                clusterId = cit->second.first;
                color = cit->second.second;
            }

            ss << "{"
               << "\"id\":\"" << escapeJson(domain) << "\","
               << "\"label\":\"" << escapeJson(domain) << "\","
               << "\"category\":\"" << escapeJson(inferCategory(domain)) << "\","
               << "\"weight\":" << weight << ","
               << "\"degree\":" << pair.second.size() << ","
               << "\"clusterId\":" << clusterId << ","
               << "\"color\":\"" << escapeJson(color) << "\""
               << "}";
        }
        ss << "],";

        // Edges (avoid duplicates by enforcing source < target)
        ss << "\"edges\":[";
        bool firstEdge = true;
        for (const auto& pair : adj) {
            const std::string& u = pair.first;
            for (const auto& npair : pair.second) {
                const std::string& v = npair.first;
                int weight = npair.second;
                if (u < v) { // emit once
                    if (!firstEdge) ss << ",";
                    firstEdge = false;
                    ss << "{"
                       << "\"source\":\"" << escapeJson(u) << "\","
                       << "\"target\":\"" << escapeJson(v) << "\","
                       << "\"weight\":" << weight
                       << "}";
                }
            }
        }
        ss << "],";

        // Clusters
        ss << "\"clusters\":[";
        for (size_t i = 0; i < clusters.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& cl = clusters[i];
            ss << "{"
               << "\"id\":" << cl.id << ","
               << "\"label\":\"" << escapeJson(cl.label) << "\","
               << "\"color\":\"" << escapeJson(cl.color) << "\","
               << "\"size\":" << cl.domains.size() << ","
               << "\"totalInteractions\":" << cl.totalInteractions << ","
               << "\"domains\":[";
            for (size_t j = 0; j < cl.domains.size(); ++j) {
                if (j > 0) ss << ",";
                ss << "\"" << escapeJson(cl.domains[j]) << "\"";
            }
            ss << "]}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
