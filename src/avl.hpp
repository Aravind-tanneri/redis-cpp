#pragma once

#include <cstdint>

struct AVLNode {
  AVLNode* parent = nullptr;
  AVLNode* left = nullptr;
  AVLNode* right = nullptr;
  uint32_t height = 1;
  uint32_t cnt = 1;
};

inline uint32_t avl_height(const AVLNode* node) {
  return node ? node->height : 0;
}

inline uint32_t avl_cnt(const AVLNode* node) {
  return node ? node->cnt : 0;
}

void avl_update(AVLNode* node);
AVLNode* avl_fix(AVLNode* node);
AVLNode* avl_del(AVLNode* node);
AVLNode* avl_offset(AVLNode* node, int64_t offset);
uint32_t avl_rank(const AVLNode* node);
