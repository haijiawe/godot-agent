#include "histogram.h"

namespace agenthost {

// 取 floor(log2(v)) 用移位循环而不是 __builtin_clzll / _BitScanReverse64：
// 本目录要能在任何编译器上独立单测，平台内建函数会把这个性质弄丢。
// 64 次循环上限，但实际平均 1~3 次，且只在写侧走一次。
std::size_t Histogram::_bucket_index(uint64_t p_value) {
	if (p_value == 0) {
		return 0;
	}

	std::size_t exponent = 0;
	uint64_t v = p_value;
	while (v > 1) {
		v >>= 1;
		++exponent;
	}

	// v 落在 [2^exponent, 2^(exponent+1) - 1]，用 exponent+1 当桶号，
	// 于是桶 0 空出来给 0 值，桶 k 的语义变成"上界 2^k - 1"。
	const std::size_t index = exponent + 1;
	return index < BUCKET_COUNT ? index : BUCKET_COUNT;
}

void Histogram::observe(uint64_t p_value) {
	const std::size_t index = _bucket_index(p_value);
	if (index >= BUCKET_COUNT) {
		overflow_bucket.fetch_add(1, std::memory_order_relaxed);
	} else {
		buckets[index].fetch_add(1, std::memory_order_relaxed);
	}

	total_count.fetch_add(1, std::memory_order_relaxed);
	total_sum.fetch_add(p_value, std::memory_order_relaxed);

	// min/max 用 CAS 循环而不是普通的 load+store：并发写时 load+store 会丢更新。
	uint64_t current_min = min_value.load(std::memory_order_relaxed);
	while (p_value < current_min &&
			!min_value.compare_exchange_weak(current_min, p_value, std::memory_order_relaxed)) {
		// compare_exchange_weak 失败时会把 current_min 刷新成最新值，循环再比一次。
	}

	uint64_t current_max = max_value.load(std::memory_order_relaxed);
	while (p_value > current_max &&
			!max_value.compare_exchange_weak(current_max, p_value, std::memory_order_relaxed)) {
	}
}

uint64_t Histogram::count() const {
	return total_count.load(std::memory_order_relaxed);
}

uint64_t Histogram::sum() const {
	return total_sum.load(std::memory_order_relaxed);
}

uint64_t Histogram::min() const {
	// 没有观测时 min_value 仍是哨兵 UINT64_MAX，直接返回会误导调用方。
	return count() == 0 ? 0 : min_value.load(std::memory_order_relaxed);
}

uint64_t Histogram::max() const {
	return max_value.load(std::memory_order_relaxed);
}

uint64_t Histogram::percentile(double p_percentile) const {
	const uint64_t total = count();
	if (total == 0) {
		return 0;
	}

	if (p_percentile <= 0.0) {
		return min();
	}
	if (p_percentile >= 100.0) {
		return max();
	}

	// 目标序号（1-based）。用 double 算再截断，
	// 避免 p=99.9 时整数乘法先溢出。
	double target_d = (p_percentile / 100.0) * double(total);
	uint64_t target = target_d < 1.0 ? 1 : uint64_t(target_d);
	if (target > total) {
		target = total;
	}

	// 桶边界是 2 的幂，直接返回上界会让"看起来更慢"的假象出现：
	// 只有一个样本 1352 µs 时，它落在桶 11（上界 2047），于是 p50 报 2047 > max 1352。
	// 分位数按定义不可能超过最大值，所以一律夹到 max。
	const uint64_t hi = max();

	uint64_t seen = 0;
	for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
		seen += buckets[i].load(std::memory_order_relaxed);
		if (seen >= target) {
			if (i == 0) {
				return 0;
			}
			// 桶 i 的上界。i <= 63，移位安全。
			const uint64_t bucket_upper = (uint64_t(1) << i) - 1;
			return bucket_upper > hi ? hi : bucket_upper;
		}
	}

	// 落进溢出桶：只能承诺"最大值"。真实分布落在 BUCKET_COUNT 之上时，
	// 报 UINT64_MAX 会让调用方以为延迟是 584 年。
	return hi;
}

void Histogram::reset() {
	for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
		buckets[i].store(0, std::memory_order_relaxed);
	}
	overflow_bucket.store(0, std::memory_order_relaxed);
	total_count.store(0, std::memory_order_relaxed);
	total_sum.store(0, std::memory_order_relaxed);
	min_value.store(UINT64_MAX, std::memory_order_relaxed);
	max_value.store(0, std::memory_order_relaxed);
}

void Histogram::merge(const Histogram &p_other) {
	for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
		buckets[i].fetch_add(p_other.buckets[i].load(std::memory_order_relaxed), std::memory_order_relaxed);
	}
	overflow_bucket.fetch_add(p_other.overflow_bucket.load(std::memory_order_relaxed), std::memory_order_relaxed);

	total_count.fetch_add(p_other.total_count.load(std::memory_order_relaxed), std::memory_order_relaxed);
	total_sum.fetch_add(p_other.total_sum.load(std::memory_order_relaxed), std::memory_order_relaxed);

	// 对齐 min/max 时同样要 CAS：别的线程可能正在写本直方图。
	const uint64_t other_min = p_other.min_value.load(std::memory_order_relaxed);
	uint64_t current_min = min_value.load(std::memory_order_relaxed);
	while (other_min < current_min &&
			!min_value.compare_exchange_weak(current_min, other_min, std::memory_order_relaxed)) {
	}

	const uint64_t other_max = p_other.max_value.load(std::memory_order_relaxed);
	uint64_t current_max = max_value.load(std::memory_order_relaxed);
	while (other_max > current_max &&
			!max_value.compare_exchange_weak(current_max, other_max, std::memory_order_relaxed)) {
	}
}

} // namespace agenthost