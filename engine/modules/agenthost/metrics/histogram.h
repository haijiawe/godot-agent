#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace agenthost {

// 固定桶直方图：64 个指数桶（每个桶覆盖 [2^(k-1), 2^k - 1]）+ 1 个溢出桶。
//
// 设计取舍：
// - 写侧只用 atomic add / CAS，无锁、不分配、不阻塞 -> 可以放在每帧/每请求的路径上。
// - 读侧不做快照，直接扫桶，因此 count 与 sum 之间可能有微小不一致；
//   监控指标不需要事务性，少一次全局锁更划算。
// - 桶宽是指数的，所以 p50 与 p99 的相对误差都在约 2 倍以内，
//   换来的是固定 64*8 字节内存、与数值范围无关的 O(64) 查询。
class Histogram {
public:
	// 桶数。改这个值等于改精度契约，先想清楚再动。
	static constexpr std::size_t BUCKET_COUNT = 64;

	// 记录一个观测值。线程安全。
	void observe(uint64_t p_value);

	// 观测总数（含溢出桶）。
	uint64_t count() const;

	// 观测值之和。注意：热路径上长期不 reset 会静默溢出。
	uint64_t sum() const;

	// 最小/最大值。没有观测时返回 0。
	uint64_t min() const;
	uint64_t max() const;

	// 返回第 p 百分位所在的桶的**上界**（p <= 0 返回最小值，p >= 100 返回最大值）。
	// 保守偏大，最多一个桶的误差 —— 延迟指标宁可报高不报低。
	uint64_t percentile(double p_percentile) const;

	// 清零。只能在确认没有并发写入时调用（引擎主线程的统计重置）。
	void reset();

	// 把 other 的桶与计数并入自己。用于把 IO 线程的局部直方图汇进全局。
	void merge(const Histogram &p_other);

private:
	// 值 -> 桶号；返回 BUCKET_COUNT 表示应计入溢出桶。纯函数，便于单测。
	static std::size_t _bucket_index(uint64_t p_value);

	// 桶 0 专用于 0 值；桶 k (1..63) 覆盖 [2^(k-1), 2^k - 1]。
	// 花括号初始化很重要：std::atomic 的默认构造不写值，
	// 数组不初始化的话桶里是垃圾，count() 会立刻返回天文数字。
	std::atomic<uint64_t> buckets[BUCKET_COUNT] = {};

	std::atomic<uint64_t> overflow_bucket = 0;

	std::atomic<uint64_t> total_count = 0;
	std::atomic<uint64_t> total_sum = 0;
	std::atomic<uint64_t> min_value = UINT64_MAX;
	std::atomic<uint64_t> max_value = 0;
};

// 桶数必须为正，否则 _bucket_index 的返回值失去意义、percentile 会越界。
static_assert(Histogram::BUCKET_COUNT > 0, "Histogram must have at least one bucket.");

} // namespace agenthost