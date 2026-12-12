#include "zset.hpp"

#include <algorithm>

namespace {

bool znode_eq(const HNode* lhs, const HNode* rhs) {
  const auto* a = static_cast<const ZNode*>(lhs);
  const auto* b = static_cast<const ZNode*>(rhs);
  return a->name == b->name;
}

bool zless(const AVLNode* lhs, double score, const std::string& name) {
  const auto* zl = static_cast<const ZNode*>(lhs);
  if (zl->score != score) return zl->score < score;
  return zl->name < name;
}

bool zless(const AVLNode* lhs, const AVLNode* rhs) {
  const auto* zr = static_cast<const ZNode*>(rhs);
  return zless(lhs, zr->score, zr->name);
}

void znode_destroy(HNode* node) {
  delete static_cast<ZNode*>(node);
}

}  // namespace

ZSet::~ZSet() {
  hmap_.clear(znode_destroy);
  root_ = nullptr;
}

ZNode* ZSet::lookup(const std::string& name) {
  if (!root_) return nullptr;
  ZNode key;
  key.name = name;
  key.hcode = str_hash(name);
  HNode* found = hmap_.lookup(static_cast<HNode*>(&key), znode_eq);
  return found ? static_cast<ZNode*>(found) : nullptr;
}

void ZSet::tree_insert(ZNode* node) {
  AVLNode* parent = nullptr;
  AVLNode** from = &root_;
  while (*from) {
    parent = *from;
    from = zless(node, parent) ? &parent->left : &parent->right;
  }
  node->parent = parent;
  node->left = nullptr;
  node->right = nullptr;
  node->height = 1;
  node->cnt = 1;
  *from = static_cast<AVLNode*>(node);
  root_ = avl_fix(static_cast<AVLNode*>(node));
}

void ZSet::update_score(ZNode* node, double new_score) {
  if (node->score == new_score) return;
  root_ = avl_del(static_cast<AVLNode*>(node));
  node->score = new_score;
  tree_insert(node);
}

bool ZSet::add(const std::string& name, double score) {
  if (ZNode* existing = lookup(name)) {
    update_score(existing, score);
    return false;
  }

  auto* node = new ZNode();
  node->name = name;
  node->score = score;
  node->hcode = str_hash(name);
  hmap_.insert(static_cast<HNode*>(node));
  tree_insert(node);
  return true;
}

bool ZSet::rem(const std::string& name) {
  ZNode key;
  key.name = name;
  key.hcode = str_hash(name);
  HNode* found = hmap_.pop(static_cast<HNode*>(&key), znode_eq);
  if (!found) return false;

  auto* node = static_cast<ZNode*>(found);
  root_ = avl_del(static_cast<AVLNode*>(node));
  delete node;
  return true;
}

std::optional<double> ZSet::score(const std::string& name) {
  ZNode* node = lookup(name);
  if (!node) return std::nullopt;
  return node->score;
}

std::optional<size_t> ZSet::rank(const std::string& name) {
  ZNode* node = lookup(name);
  if (!node) return std::nullopt;
  return static_cast<size_t>(avl_rank(static_cast<const AVLNode*>(node)));
}

std::vector<std::pair<std::string, double>> ZSet::range(int64_t start, int64_t stop) {
  std::vector<std::pair<std::string, double>> out;
  int64_t n = static_cast<int64_t>(avl_cnt(root_));
  if (n == 0) return out;

  if (start < 0) start += n;
  if (stop < 0) stop += n;
  start = std::max<int64_t>(0, start);
  stop = std::min<int64_t>(n - 1, stop);
  if (start > stop) return out;

  // Walk to index 0 (leftmost), then offset to `start`
  AVLNode* cur = root_;
  while (cur->left) cur = cur->left;
  cur = avl_offset(cur, start);

  for (int64_t i = start; i <= stop && cur != nullptr; ++i) {
    auto* z = static_cast<ZNode*>(cur);
    out.emplace_back(z->name, z->score);
    cur = avl_offset(cur, 1);
  }
  return out;
}

std::vector<std::pair<std::string, double>> ZSet::query(double min_score,
                                                        const std::string& min_name,
                                                        int64_t offset,
                                                        size_t limit) {
  std::vector<std::pair<std::string, double>> out;
  if (limit == 0 || !root_) return out;

  AVLNode* found = nullptr;
  for (AVLNode* cur = root_; cur != nullptr;) {
    if (zless(cur, min_score, min_name)) {
      cur = cur->right;
    } else {
      found = cur;
      cur = cur->left;
    }
  }
  if (!found) return out;

  AVLNode* cur = avl_offset(found, offset);
  for (size_t i = 0; i < limit && cur != nullptr; ++i) {
    auto* z = static_cast<ZNode*>(cur);
    out.emplace_back(z->name, z->score);
    cur = avl_offset(cur, 1);
  }
  return out;
}
