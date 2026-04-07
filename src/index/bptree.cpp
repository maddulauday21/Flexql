#include "index/bptree.h"
#include <algorithm>

namespace flexql {

/* ---- find_leaf with optional path tracking ---- */

BPlusTree::Node* BPlusTree::find_leaf(int64_t key, std::vector<Node*>* path) const {
    if (!root_) return nullptr;
    Node* cur = root_;
    while (!cur->is_leaf) {
        if (path) path->push_back(cur);
        size_t i = 0;
        while (i < cur->keys.size() && key >= cur->keys[i]) ++i;
        cur = cur->children[i];
    }
    return cur;
}

void BPlusTree::destroy(Node* node) {
    if (!node) return;
    if (!node->is_leaf) {
        for (auto* c : node->children) destroy(c);
    }
    delete node;
}

/* ---- insert ---- */

void BPlusTree::insert_into_leaf(Node* leaf, int64_t key, size_t val) {
    auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), key);
    auto pos = it - leaf->keys.begin();
    leaf->keys.insert(it, key);
    leaf->values.insert(leaf->values.begin() + pos, val);
}

void BPlusTree::split_leaf(Node* leaf, std::vector<Node*>& path) {
    auto* fresh = new Node();
    int mid = static_cast<int>(leaf->keys.size()) / 2;

    fresh->keys.assign(leaf->keys.begin() + mid, leaf->keys.end());
    fresh->values.assign(leaf->values.begin() + mid, leaf->values.end());
    fresh->next_leaf = leaf->next_leaf;

    leaf->keys.resize(mid);
    leaf->values.resize(mid);
    leaf->next_leaf = fresh;

    insert_into_parent(leaf, fresh->keys[0], fresh, path);
}

void BPlusTree::insert_into_parent(Node* left, int64_t key, Node* right, std::vector<Node*>& path) {
    if (left == root_) {
        auto* nr = new Node();
        nr->is_leaf = false;
        nr->keys.push_back(key);
        nr->children.push_back(left);
        nr->children.push_back(right);
        root_ = nr;
        return;
    }

    /* Pop the parent from the path stack — O(1) instead of find_parent O(n) */
    Node* parent = path.back();
    path.pop_back();

    auto it = std::lower_bound(parent->keys.begin(), parent->keys.end(), key);
    auto pos = it - parent->keys.begin();
    parent->keys.insert(it, key);
    parent->children.insert(parent->children.begin() + pos + 1, right);

    if (static_cast<int>(parent->keys.size()) >= ORDER)
        split_internal(parent, path);
}

void BPlusTree::split_internal(Node* node, std::vector<Node*>& path) {
    auto* fresh = new Node();
    fresh->is_leaf = false;
    int mid = static_cast<int>(node->keys.size()) / 2;
    int64_t up_key = node->keys[mid];

    fresh->keys.assign(node->keys.begin() + mid + 1, node->keys.end());
    fresh->children.assign(node->children.begin() + mid + 1, node->children.end());

    node->keys.resize(mid);
    node->children.resize(mid + 1);

    insert_into_parent(node, up_key, fresh, path);
}

void BPlusTree::insert(int64_t key, size_t row_index) {
    if (!root_) {
        root_ = new Node();
        root_->keys.push_back(key);
        root_->values.push_back(row_index);
        ++size_;
        return;
    }

    std::vector<Node*> path;
    Node* leaf = find_leaf(key, &path);

    /* duplicate key? update in place */
    for (size_t i = 0; i < leaf->keys.size(); ++i) {
        if (leaf->keys[i] == key) {
            leaf->values[i] = row_index;
            return;
        }
    }

    insert_into_leaf(leaf, key, row_index);
    ++size_;

    if (static_cast<int>(leaf->keys.size()) >= ORDER)
        split_leaf(leaf, path);
}

/* ---- find ---- */

std::optional<size_t> BPlusTree::find(int64_t key) const {
    Node* leaf = find_leaf(key);
    if (!leaf) return std::nullopt;
    for (size_t i = 0; i < leaf->keys.size(); ++i) {
        if (leaf->keys[i] == key) return leaf->values[i];
    }
    return std::nullopt;
}

/* ---- remove (simple: leaf-only, no rebalance) ---- */

bool BPlusTree::remove(int64_t key) {
    Node* leaf = find_leaf(key);
    if (!leaf) return false;
    for (size_t i = 0; i < leaf->keys.size(); ++i) {
        if (leaf->keys[i] == key) {
            leaf->keys.erase(leaf->keys.begin() + i);
            leaf->values.erase(leaf->values.begin() + i);
            --size_;
            return true;
        }
    }
    return false;
}

/* ---- clear ---- */

void BPlusTree::clear() {
    destroy(root_);
    root_ = nullptr;
    size_ = 0;
}

} // namespace flexql
