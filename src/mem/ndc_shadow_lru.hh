/**
 * @file
 * Diagnostic-only shadow model for the classic 3C miss classification
 * (Phase 4-mini, item 2): a fully associative LRU cache of the same number
 * of lines as the real one. It sees the same request stream and holds no
 * data. A miss of the real cache is
 *   - cold:     the line was never accessed before (the managers' existing
 *               cold-miss tracking),
 *   - capacity: otherwise, if the shadow misses too,
 *   - conflict: otherwise (the shadow hits).
 * Off by default; it costs about 80 bytes of host memory per cache line.
 */

#ifndef __MEM_NDC_SHADOW_LRU_HH__
#define __MEM_NDC_SHADOW_LRU_HH__

#include <cstdint>
#include <list>
#include <unordered_map>

namespace gem5
{

namespace memory
{

class NDCShadowLRU
{
  public:
    explicit NDCShadowLRU(uint64_t lines) : capacity(lines)
    {
        where.reserve(lines);
    }

    /** Access a line; true if the fully associative LRU cache held it.
     *  The line becomes the most recently used one. */
    bool
    access(uint64_t line)
    {
        auto it = where.find(line);
        if (it != where.end()) {
            order.splice(order.begin(), order, it->second);
            return true;
        }
        if (where.size() == capacity) {
            where.erase(order.back());
            order.pop_back();
        }
        order.push_front(line);
        where[line] = order.begin();
        return false;
    }

  private:
    const uint64_t capacity;
    std::list<uint64_t> order;                  ///< most recent first
    std::unordered_map<uint64_t, std::list<uint64_t>::iterator> where;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_SHADOW_LRU_HH__
