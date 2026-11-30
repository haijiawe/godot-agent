#include "core/session.h"

namespace agent {

void CancelToken::cancel(const String &p_reason) {
	reason = p_reason;
	cancelled.store(true, std::memory_order_release);
}

void CancelToken::reset() {
	cancelled.store(false, std::memory_order_release);
	reason = String();
}

} // namespace agent
