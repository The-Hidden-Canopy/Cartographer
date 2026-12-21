#pragma once

#include <carto/eval/cache.hpp>
#include <carto/eval/receipt.hpp>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace carto::eval {

// A scheduler result is a candidate only. The scheduler never publishes it to
// a graph or cache; the owner must revalidate the ticket before committing it.
struct EvaluationCandidate {
    EvaluationTicket ticket;
    EvaluationReceipt receipt;
    std::optional<EvaluationCacheValue> output;
    std::optional<core::Diagnostic> diagnostic;
};

using EvaluationFunction = std::function<core::Result<EvaluationCacheValue>()>;

// Workers take every queued interactive job before any background job, so
// geometry a user is waiting on is not held behind baking. Order within a
// priority stays first in, first out.
enum class EvaluationPriority : std::uint8_t {
    interactive,
    background,
};

// Lets a running evaluation see that its result is no longer wanted. A
// cancelled job's result is never offered for publication, whatever it
// returns, so checking is only a way to stop early.
class EvaluationContext {
public:
    EvaluationContext() = default;
    [[nodiscard]] bool cancellation_requested() const noexcept {
        return cancelled_ && cancelled_->load(std::memory_order_acquire);
    }

private:
    friend class EvaluationScheduler;
    explicit EvaluationContext(std::shared_ptr<const std::atomic<bool>> cancelled)
        : cancelled_(std::move(cancelled)) {}
    std::shared_ptr<const std::atomic<bool>> cancelled_;
};

using CancellableEvaluationFunction =
    std::function<core::Result<EvaluationCacheValue>(const EvaluationContext&)>;
using EvaluationTicketPredicate = std::function<bool(const EvaluationTicket&)>;

class EvaluationScheduler {
public:
    explicit EvaluationScheduler(
        std::size_t worker_count = 1U,
        std::size_t max_outstanding = 64U);
    ~EvaluationScheduler();

    EvaluationScheduler(const EvaluationScheduler&) = delete;
    EvaluationScheduler& operator=(const EvaluationScheduler&) = delete;
    EvaluationScheduler(EvaluationScheduler&&) = delete;
    EvaluationScheduler& operator=(EvaluationScheduler&&) = delete;

    [[nodiscard]] core::Result<void> submit(
        EvaluationTicket ticket,
        EvaluationFunction evaluate,
        EvaluationPriority priority = EvaluationPriority::background);
    [[nodiscard]] core::Result<void> submit_cancellable(
        EvaluationTicket ticket,
        CancellableEvaluationFunction evaluate,
        EvaluationPriority priority = EvaluationPriority::background);
    // Cancels every queued or running job whose ticket matches. Queued jobs
    // never run; each cancelled job still yields one stale candidate with a
    // diagnostic and no output, so outstanding() stays exact. Returns how
    // many jobs were cancelled. The predicate runs under the scheduler lock
    // and must not call back into the scheduler.
    std::size_t cancel(const EvaluationTicketPredicate& matches);
    [[nodiscard]] std::optional<EvaluationCandidate> poll();
    [[nodiscard]] std::size_t outstanding() const noexcept;
    void stop() noexcept;

private:
    struct Job {
        EvaluationTicket ticket;
        CancellableEvaluationFunction evaluate;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };

    struct Running {
        EvaluationTicket ticket;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };

    [[nodiscard]] core::Result<void> enqueue(
        EvaluationTicket ticket,
        CancellableEvaluationFunction evaluate,
        EvaluationPriority priority);
    void worker(std::stop_token stop_token);

    mutable std::mutex mutex_;
    std::condition_variable_any work_available_;
    std::deque<Job> interactive_jobs_;
    std::deque<Job> background_jobs_;
    std::vector<Running> running_;
    std::deque<EvaluationCandidate> completed_;
    std::vector<std::jthread> workers_;
    std::size_t max_outstanding_;
    std::size_t outstanding_ = 0U;
    bool stopping_ = false;
};

} // namespace carto::eval
