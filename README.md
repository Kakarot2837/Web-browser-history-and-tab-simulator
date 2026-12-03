# AeroBrowser: Full-Stack C++17 Web Browser & Live Data Structures Simulator

A production-grade Web Browser Simulator built with a **native C++17 REST backend** and a modern **Chrome/Arc-style Web Browser frontend**, featuring live website navigation and an interactive **Data Structures DevTools Visualizer**.

---

## 🛠️ Tech Stack & Constraints
- **Native Backend:** Pure C++17 (`src/api_connector.cpp` + modular headers in `include/`) using `cpp-httplib` (`include/httplib.h`).
- **Zero Third-Party JSON Dependencies:** Custom lightweight manual JSON parsing and serialization helpers (no `nlohmann/json`), ensuring instant, zero-dependency compilation on Windows MinGW-w64.
- **Compiler Target:** Windows MSYS2 MinGW-w64:
  ```powershell
  g++ -std=c++17 src/api_connector.cpp -o backend.exe -lws2_32
  ```
- **Modern Frontend:** Single-page application in `public/index.html` using Tailwind CSS (CDN), FontAwesome 6 (CDN), and Vanilla JavaScript (zero npm/node build steps required).
- **Persistent Storage:** Local CSV and TXT files (`data/history.csv`, `data/bookmarks.txt`) loaded on boot and automatically saved on mutations.

---

## 📂 Project Architecture
```text
browser_simulator/
├── include/
│   ├── httplib.h          # Single-header HTTP/HTTPS multi-threaded server
│   ├── HistoryTree.h      # General N-ary Tree + Pre-Order Depth-First Search (DFS)
│   ├── TabList.h          # Doubly Linked List + LIFO Closed Tab Stack
│   ├── HashTable.h        # Separate Chaining Domain Index (M = 101 prime buckets)
│   ├── MaxHeap.h          # Binary Max Heap for Top Visited Sites ranking
│   ├── TabGraph.h         # Weighted Undirected Graph + BFS Task Clustering
│   └── BonusDS.h          # Trie for URL Autocomplete + FCFS Download Queue
├── src/
│   └── api_connector.cpp  # REST API Server & static file server on http://localhost:8080
├── public/
│   └── index.html         # Chrome/Arc Browser UI, Live Viewport, & DS DevTools Drawer
├── data/
│   ├── history.csv        # Persistent browsing history tree in CSV format
│   └── bookmarks.txt      # Persistent user bookmarks with folders
├── run.bat                # 1-Click launcher (starts backend & opens default browser)
└── backend.exe            # Pre-compiled high-performance Windows native executable
```

---

## 🧠 Data Structures Implemented & Visualized

### 1. General N-ary Tree + DFS (`HistoryTree.h`)
- **Structure:** Hierarchical browsing session tree where back/forward steps and branch navigations create subtrees.
- **Algorithm:** Pre-Order Depth-First Search (DFS) traversal tracks node visits, depth levels, and parent-child relationships.
- **DevTools:** Visual tree hierarchy with active `HEAD` pointer, pre-order execution sequence table, and interactive "Step DFS" animation.

### 2. Doubly Linked List + LIFO Stack (`TabList.h`)
- **Structure:** Open browser tabs are stored in a Doubly Linked List with `prev` and `next` pointers for $O(1)$ tab creation, deletion, and reordering.
- **Stack:** Closed tabs are pushed to a Last-In, First-Out (LIFO) stack, enabling instant undo/restore (`Ctrl+Shift+T`).
- **DevTools:** Interactive node chain with bidirectional arrows, head/tail diagnostics, active node highlight, and visual LIFO stack inspector.

### 3. Separate Chaining Hash Table (`HashTable.h`)
- **Structure:** $M = 101$ fixed buckets using a polynomial rolling hash function ($h(s) = \sum s[i] \cdot 33^{n-1-i} \pmod{101}$).
- **Collision Resolution:** Linked list chains attached to each bucket index.
- **DevTools:** Live telemetry (load factor $\alpha = N/M$, max chain length, total collisions, empty buckets), bucket grid inspection, and interactive domain hash calculator.

### 4. Binary Max Heap (`MaxHeap.h`)
- **Structure:** Array-backed complete binary tree satisfying the max heap property (`parent >= children`) prioritizing sites by visit count.
- **Algorithms:** $O(\log N)$ `heapifyUp` and `heapifyDown` upon navigations; $O(1)$ `peek` root site.
- **DevTools:** 1D array indexing view (`parent(i) = ⌊(i-1)/2⌋`, `left(i) = 2i+1`, `right(i) = 2i+2`), visual tree levels, and "+1 Simulate Visit" button to watch heapify operations live.

### 5. Weighted Undirected Graph + BFS Task Clustering (`TabGraph.h`)
- **Structure:** Vertices represent domains; weighted edges capture navigation transitions between sites.
- **Algorithms:**
  - **BFS Connected Components:** Discovers and groups domains into browsing task clusters (e.g., "Development Tasks", "Knowledge & Reference", "Media").
  - **BFS Shortest Path:** Finds the minimum transition path between any two domains.
- **DevTools:** Visual cluster cards, adjacency matrix with edge weights, and interactive BFS pathfinder.

### 6. Trie & FCFS Download Queue (`BonusDS.h`)
- **Trie (Prefix Tree):** Multi-way tree storing URLs and keywords for instant $O(L)$ omnibox autocomplete suggestions with frequency ranking.
- **FCFS Download Queue:** First-Come, First-Served background queue with an asynchronous worker thread simulating real-time download chunks, speed (KB/s), and progress percentage.

---

## 🚀 Quick Start Guide

### Option 1: One-Click Launch (Windows)
Double-click `run.bat` or run in PowerShell:
```powershell
.\run.bat
```
This starts `backend.exe` and opens `http://localhost:8080` in your browser.

### Option 2: Compile from Scratch with MinGW-w64
```powershell
g++ -std=c++17 src/api_connector.cpp -o backend.exe -lws2_32
.\backend.exe
```
Then navigate to: [http://localhost:8080](http://localhost:8080).

---

## 🌐 Live Web Browsing Features
- **Chrome / Arc Aesthetic:** Tab strip with favicons, close buttons, active tab indicators, pinned tabs, and restore button.
- **Omnibox with Trie Autocomplete:** Type domains or search terms for real-time suggestions ranked by visit frequency.
- **Live Website Loading:** Embeds live websites via `<iframe>`, with a built-in **Live Proxy & Reader Engine** (`/api/proxy?url=...`) for sites enforcing `X-Frame-Options: SAMEORIGIN` or strict CSP.
- **DevTools Drawer:** Toggleable bottom drawer with 6 dedicated tabs visualizing every underlying data structure in real time.
