#pragma once

#include <carto/eval/scheduler.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace carto::eval {

// A device submission that a scheduler worker can wait on. wait() blocks until
// the device has finished every command that reads or writes the submission's
// storage, and reports device loss or other failure as an error.
template <typename Submission>
concept WaitableDeviceSubmission = requires(Submission& submission) {
    { submission.wait() } -> std::same_as<core::Result<void>>;
};

// Builds a cancellable evaluation that records device work, waits for it on a
// scheduler worker and then reads its product, so the UI thread never waits on
// a fence. `submit(context)` returns core::Result<Submission>; `collect(
// submission, context)` returns core::Result<EvaluationCacheValue>.
//
// A cancellation request is honored before submission and after the wait, but
// never in between: storage the device may still use is not released early.
// The result is a scheduler candidate like any other and must still pass the
// owner's publication checks.
template <typename Submit, typename Collect>
[[nodiscard]] CancellableEvaluationFunction make_device_submission_evaluation(
    Submit submit,
    Collect collect) {
    return [submit = std::move(submit), collect = std::move(collect)](
               const EvaluationContext& context) -> core::Result<EvaluationCacheValue> {
        using Result = core::Result<EvaluationCacheValue>;
        if (context.cancellation_requested())
            return Result::failure(core::Diagnostic(
                core::ErrorCode::stale_data, "device evaluation cancelled before submission"));
        auto submission = submit(context);
        static_assert(WaitableDeviceSubmission<std::remove_cvref_t<decltype(submission.value())>>,
            "device submissions must provide core::Result<void> wait()");
        if (!submission) return Result::failure(submission.error().with_context("device submission"));
        if (auto waited = submission.value().wait(); !waited)
            return Result::failure(waited.error().with_context("device submission wait"));
        if (context.cancellation_requested())
            return Result::failure(core::Diagnostic(
                core::ErrorCode::stale_data, "device evaluation cancelled during submission"));
        return collect(submission.value(), context);
    };
}

} // namespace carto::eval
