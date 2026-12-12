#pragma once

#include "avl.hpp"
#include "hashtable.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct ZNode : AVLNode, HNode {
  double score = 0.0;
  std::string name;
};

// Sorted Set backed by an AVL tree (ordered by score, name) and an HMap (Ch. 11).
class ZSet {
 public:
  ZSet() = default;
  ~ZSet();

  ZSet(const ZSet&) = delete;
  ZSet& operator=(const ZSet&) = delete;

  bool add(const std::string& name, double score);
  bool rem(const std::string& name);
  std::optional<double> score(const std::string& name);
  std::optional<size_t> rank(const std::string& name);
  std::vector<std::pair<std::string, double>> range(int64_t start, int64_t stop);
  std::vector<std::pair<std::string, double>> query(double min_score,
                                                    const std::string& min_name,
                                                    int64_t offset,
                                                    size_t limit);
  size_t size() const { return hmap_.size(); }
  AVLNode* root() const { return root_; }

 private:
  ZNode* lookup(const std::string& name);
  void tree_insert(ZNode* node);
  void update_score(ZNode* node, double new_score);

  AVLNode* root_ = nullptr;
  HMap hmap_;
};
