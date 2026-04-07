#ifndef FLEXQL_BPTREE_H
#define FLEXQL_BPTREE_H

#include <vector>
#include <cstdint>
#include <optional>

namespace flexql {

/*
 * B+ Tree for primary key indexing.
 * Maps int64_t keys to row indices (size_t).
 * Order = max children per internal node.
 *
 * Uses path tracking during descent to avoid the O(n) find_parent() call.
 */
class BPlusTree {
public:
    static constexpr int ORDER = 64;

    BPlusTree() = default;
    ~BPlusTree() { clear(); }

    BPlusTree(const BPlusTree&) = delete;
    BPlusTree& operator=(const BPlusTree&) = delete;

    void insert(int64_t key, size_t row_index);
    std::optional<size_t> find(int64_t key) const;
    bool remove(int64_t key);
    void clear();
    size_t size() const { return size_; }

private:
    struct Node {
        bool is_leaf = true;
        std::vector<int64_t> keys;
        // For leaf nodes: values[i] = row index for keys[i]
        std::vector<size_t> values;
        // For internal nodes: children pointers
        std::vector<Node*> children;
        // Leaf linked list
        Node* next_leaf = nullptr;
    };

    Node* root_ = nullptr;
    size_t size_ = 0;

    /* find_leaf now optionally records the path from root to the leaf's parent */
    Node* find_leaf(int64_t key, std::vector<Node*>* path = nullptr) const;

    void insert_into_leaf(Node* leaf, int64_t key, size_t val);
    void split_leaf(Node* leaf, std::vector<Node*>& path);
    void insert_into_parent(Node* left, int64_t key, Node* right, std::vector<Node*>& path);
    void split_internal(Node* node, std::vector<Node*>& path);
    void destroy(Node* node);
};

} // namespace flexql

#endif // FLEXQL_BPTREE_H
