#include "offline_buffer.h"

#include <string.h>

OfflineBuffer::OfflineBuffer() : _head(0), _count(0), _dropped(0) {}

void OfflineBuffer::begin() {
  _head = 0;
  _count = 0;
  _dropped = 0;
}

bool OfflineBuffer::push(const char* payload) {
  if (payload == nullptr) {
    return false;
  }
  size_t len = strlen(payload);
  if (len == 0 || len >= OFFLINE_PAYLOAD_MAX) {
    return false;  // 空报文或超过槽位长度（正常报文 ~110 字节，不会走到这里）
  }

  // 满了：丢最旧的一条，腾出位置（新数据比旧数据更有价值）
  if (_count == OFFLINE_BUFFER_CAPACITY) {
    _head = (_head + 1) % OFFLINE_BUFFER_CAPACITY;
    _count--;
    _dropped++;
  }

  int tail = (_head + _count) % OFFLINE_BUFFER_CAPACITY;
  memcpy(_slots[tail], payload, len + 1);  // 连同结尾 '\0' 一起复制
  _count++;
  return true;
}

const char* OfflineBuffer::peek() const {
  if (_count == 0) {
    return nullptr;
  }
  return _slots[_head];
}

void OfflineBuffer::pop() {
  if (_count == 0) {
    return;
  }
  _head = (_head + 1) % OFFLINE_BUFFER_CAPACITY;
  _count--;
}

int OfflineBuffer::count() const {
  return _count;
}

int OfflineBuffer::capacity() const {
  return OFFLINE_BUFFER_CAPACITY;
}

uint32_t OfflineBuffer::droppedCount() const {
  return _dropped;
}
