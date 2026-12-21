#include <carto/attributes/set.hpp>
#include <carto/attributes/provenance.hpp>
#include <carto/attributes/transfer.hpp>
#include <carto/eval/cache.hpp>
#include <carto/eval/device_job.hpp>
#include <carto/eval/graph.hpp>
#include <carto/eval/receipt.hpp>
#include <carto/eval/scheduler.hpp>
#include <carto/geometry/primitives.hpp>
#include <carto/mesh_attributes/provenance.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <locale>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

class TestFailure final : public std::runtime_error {
public:
    explicit TestFailure(const std::string& message) : std::runtime_error(message) {}
};

#define REQUIRE(condition)                                                               \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            throw TestFailure(std::string("requirement failed: ") + #condition);         \
        }                                                                                \
    } while (false)

carto::eval::NodeTypeDefinition source_type() {
    using namespace carto::eval;
    return NodeTypeDefinition{
        NodeTypeId{"source_mesh"},
        {PortDescriptor{PortId{"mesh"}, PortDirection::output, ValueKind::editable_mesh}},
    };
}

carto::eval::NodeTypeDefinition transform_type() {
    using namespace carto::eval;
    return NodeTypeDefinition{
        NodeTypeId{"transform"},
        {
            PortDescriptor{PortId{"source"}, PortDirection::input, ValueKind::editable_mesh},
            PortDescriptor{PortId{"result"}, PortDirection::output, ValueKind::editable_mesh},
        },
    };
}

carto::eval::NodeTypeDefinition output_type() {
    using namespace carto::eval;
    return NodeTypeDefinition{
        NodeTypeId{"output"},
        {PortDescriptor{PortId{"mesh"}, PortDirection::input, ValueKind::editable_mesh}},
    };
}

void graph_rejects_cycles_and_preserves_deterministic_order() {
    using namespace carto;
    eval::EvaluationGraph graph;
    REQUIRE(graph.register_type(source_type()));
    REQUIRE(graph.register_type(transform_type()));
    REQUIRE(graph.register_type(output_type()));
    const auto source = graph.create_node(eval::NodeTypeId{"source_mesh"}, "source-v1");
    const auto transform = graph.create_node(eval::NodeTypeId{"transform"}, "transform-v1");
    const auto output = graph.create_node(eval::NodeTypeId{"output"}, "output-v1");
    REQUIRE(source && transform && output);
    REQUIRE(graph.connect({
        source.value(), {"mesh"}, transform.value(), {"source"}}));
    REQUIRE(graph.connect({
        transform.value(), {"result"}, output.value(), {"mesh"}}));
    REQUIRE(graph.validate());
    const auto order = graph.topological_order();
    REQUIRE(order);
    REQUIRE(order.value().size() == 3U);
    REQUIRE(order.value().front() == source.value());
    REQUIRE(order.value().back() == output.value());
    const auto digest = graph.content_digest();
    REQUIRE(digest.size() == 64U);

    const auto cycle = graph.connect({
        transform.value(), {"result"}, transform.value(), {"source"}});
    REQUIRE(!cycle);
    REQUIRE(cycle.error().code == core::ErrorCode::cycle_detected);
    REQUIRE(graph.connection_count() == 2U);

    const auto serialized = graph.serialize();
    REQUIRE(serialized);
    const auto reopened = eval::EvaluationGraph::deserialize(serialized.value());
    REQUIRE(reopened);
    REQUIRE(reopened.value().content_digest() == graph.content_digest());
    REQUIRE(reopened.value().node_count() == graph.node_count());
    REQUIRE(reopened.value().connection_count() == graph.connection_count());

    const auto trailing = eval::EvaluationGraph::deserialize(serialized.value() + "unexpected");
    REQUIRE(!trailing);
    REQUIRE(trailing.error().code == core::ErrorCode::validation_failed);

    const auto unsafe_digest = graph.create_node(eval::NodeTypeId{"source_mesh"}, "bad digest");
    REQUIRE(!unsafe_digest);
    REQUIRE(unsafe_digest.error().code == core::ErrorCode::invalid_argument);
}

void graph_codec_preserves_exact_unsigned_revisions_across_locales() {
    using namespace carto;
    const auto encoded = [](std::string_view parameter_revision) {
        return std::string("CARTOGRAPHER_EVAL_GRAPH 1\nREVISION ") +
            std::to_string(core::Revision::max_value() - 1U) +
            "\nTYPES 1\nTYPE source_mesh 1\nPORT mesh 1 2\nNODES 1\n" +
            "NODE 1234 source_mesh " + std::string(parameter_revision) +
            " source-v1\nCONNECTIONS 0\nEND\n";
    };
    const auto graph = eval::EvaluationGraph::deserialize(
        encoded(std::to_string(core::Revision::max_value() - 2U)));
    REQUIRE(graph);
    REQUIRE(graph.value().find_node(eval::NodeId{1234U})->parameter_revision ==
        core::Revision{core::Revision::max_value() - 2U});
    for (const auto token : {"-3", "+1234", "18446744073709551616", "1234x"}) {
        const auto rejected = eval::EvaluationGraph::deserialize(encoded(token));
        REQUIRE(!rejected);
        REQUIRE(rejected.error().code == core::ErrorCode::validation_failed);
    }

    class ScopedGlobalLocale {
    public:
        explicit ScopedGlobalLocale(const std::locale& next)
            : previous_(std::locale::global(next)) {}
        ~ScopedGlobalLocale() { std::locale::global(previous_); }
    private:
        std::locale previous_;
    };
    class GroupedNumbers final : public std::numpunct<char> {
    protected:
        char do_thousands_sep() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
    };
    const ScopedGlobalLocale classic(std::locale::classic());
    const auto canonical = graph.value().serialize();
    REQUIRE(canonical);
    const auto digest = graph.value().content_digest();
    {
        const ScopedGlobalLocale grouped(
            std::locale(std::locale::classic(), new GroupedNumbers));
        const auto serialized = graph.value().serialize();
        REQUIRE(serialized && serialized.value() == canonical.value());
        REQUIRE(graph.value().content_digest() == digest);
        const auto reopened = eval::EvaluationGraph::deserialize(canonical.value());
        REQUIRE(reopened && reopened.value().content_digest() == digest);
    }
}

void graph_admits_large_fanout_and_rejects_a_late_competing_input() {
    using namespace carto;
    constexpr std::size_t outputs = 4'096U;
    const auto encoded = [](bool competing_input) {
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream << "CARTOGRAPHER_EVAL_GRAPH 1\nREVISION 10000\nTYPES 2\n"
               << "TYPE source_mesh 1\nPORT mesh 1 2\n"
               << "TYPE output 1\nPORT mesh 0 2\nNODES " << outputs + 2U << '\n'
               << "NODE 1 source_mesh 0 source-v1\nNODE 2 source_mesh 0 other-v1\n";
        for (std::size_t index = 0U; index < outputs; ++index) {
            stream << "NODE " << index + 3U << " output 0 sink-v1\n";
        }
        stream << "CONNECTIONS " << outputs + (competing_input ? 1U : 0U) << '\n';
        for (std::size_t index = 0U; index < outputs; ++index) {
            stream << "LINK 1 mesh " << index + 3U << " mesh\n";
        }
        if (competing_input) stream << "LINK 2 mesh " << outputs + 2U << " mesh\n";
        stream << "END\n";
        return stream.str();
    };
    const auto graph = eval::EvaluationGraph::deserialize(encoded(false));
    REQUIRE(graph && graph.value().connection_count() == outputs);
    const auto order = graph.value().topological_order();
    REQUIRE(order && order.value().size() == outputs + 2U);
    const auto conflict = eval::EvaluationGraph::deserialize(encoded(true));
    REQUIRE(!conflict && conflict.error().code == core::ErrorCode::validation_failed);
}

void cache_and_publication_gate_reject_stale_worker_results() {
    using namespace carto;
    eval::EvaluationCache cache;
    const eval::EvaluationCacheKey key{eval::NodeId{1U}, core::Revision{4U}, "dependency-a"};
    REQUIRE(cache.put(key, eval::EvaluationCacheValue{"output-a"}));
    REQUIRE(cache.find(key).has_value());
    REQUIRE(cache.find(key)->output_digest == "output-a");
    const auto exhausted_cache = cache.put(
        eval::EvaluationCacheKey{
            eval::NodeId{2U}, core::Revision{core::Revision::max_value()}, "dependency-b"},
        eval::EvaluationCacheValue{"output-b"});
    REQUIRE(!exhausted_cache);
    REQUIRE(exhausted_cache.error().code == core::ErrorCode::invalid_argument);

    const eval::EvaluationTicket ticket{
        eval::NodeId{1U}, core::Revision{8U}, core::Revision{4U}, "dependency-a"};
    REQUIRE(eval::validate_publication(
        ticket, core::Revision{8U}, core::Revision{4U}, "dependency-a"));
    const auto stale = eval::validate_publication(
        ticket, core::Revision{9U}, core::Revision{4U}, "dependency-a");
    REQUIRE(!stale);
    REQUIRE(stale.error().code == core::ErrorCode::stale_data);

    const eval::EvaluationReceipt exhausted_receipt{
        eval::NodeId{1U}, core::Revision{core::Revision::max_value()}, core::Revision{4U},
        "dependency-a", "output-a", eval::EvaluationStatus::evaluated};
    const auto invalid_receipt = eval::validate(exhausted_receipt);
    REQUIRE(!invalid_receipt);
    REQUIRE(invalid_receipt.error().code == core::ErrorCode::invalid_state);
}

void scheduler_is_bounded_and_only_returns_candidates() {
    using namespace carto;
    eval::EvaluationScheduler scheduler(1U, 1U);
    const eval::EvaluationTicket ticket{
        eval::NodeId{7U}, core::Revision{2U}, core::Revision{1U}, "dependency"};
    REQUIRE(scheduler.submit(ticket, [] {
        return core::Result<eval::EvaluationCacheValue>::success(
            eval::EvaluationCacheValue{"candidate-output"});
    }));
    const auto full = scheduler.submit(ticket, [] {
        return core::Result<eval::EvaluationCacheValue>::success(
            eval::EvaluationCacheValue{"second-output"});
    });
    REQUIRE(!full);
    REQUIRE(full.error().code == core::ErrorCode::invalid_state);
    scheduler.stop();
    const auto candidate = scheduler.poll();
    REQUIRE(candidate.has_value());
    REQUIRE(candidate->receipt.status == eval::EvaluationStatus::evaluated);
    REQUIRE(candidate->output.has_value());
    REQUIRE(candidate->output->output_digest == "candidate-output");
    REQUIRE(scheduler.outstanding() == 0U);
}

void scheduler_shutdown_rejects_new_work_and_preserves_failure_receipts() {
    using namespace carto;
    eval::EvaluationScheduler scheduler(2U, 4U);
    const eval::EvaluationTicket throwing_ticket{
        eval::NodeId{8U}, core::Revision{3U}, core::Revision{2U}, "throwing"};
    const eval::EvaluationTicket failed_ticket{
        eval::NodeId{9U}, core::Revision{3U}, core::Revision{2U}, "failed"};
    REQUIRE(scheduler.submit(throwing_ticket, []() -> core::Result<eval::EvaluationCacheValue> {
        throw std::runtime_error("adversarial evaluator failure");
    }));
    REQUIRE(scheduler.submit(failed_ticket, [] {
        return core::Result<eval::EvaluationCacheValue>::failure(
            core::Diagnostic(core::ErrorCode::validation_failed, "candidate rejected"));
    }));

    scheduler.stop();
    scheduler.stop();
    const auto rejected = scheduler.submit(throwing_ticket, [] {
        return core::Result<eval::EvaluationCacheValue>::success(
            eval::EvaluationCacheValue{"must-not-run"});
    });
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == core::ErrorCode::invalid_state);

    std::size_t failed_candidates = 0U;
    while (const auto candidate = scheduler.poll()) {
        REQUIRE(candidate->receipt.status == eval::EvaluationStatus::failed);
        REQUIRE(candidate->diagnostic.has_value());
        ++failed_candidates;
    }
    REQUIRE(failed_candidates == 2U);
    REQUIRE(scheduler.outstanding() == 0U);
}

namespace scheduler_test {

using namespace carto;

eval::EvaluationTicket ticket(std::uint64_t node, std::string dependency) {
    return eval::EvaluationTicket{
        eval::NodeId{node}, core::Revision{1U}, core::Revision{1U}, std::move(dependency)};
}

core::Result<eval::EvaluationCacheValue> output(std::string digest) {
    return core::Result<eval::EvaluationCacheValue>::success(eval::EvaluationCacheValue{std::move(digest)});
}

// Spins until `flag` is set, giving up after ten seconds so a broken
// scheduler fails the test instead of hanging it.
bool wait_for(const std::atomic<bool>& flag) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!flag.load()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

std::vector<eval::EvaluationCandidate> drain(eval::EvaluationScheduler& scheduler, std::size_t count) {
    std::vector<eval::EvaluationCandidate> candidates;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (candidates.size() < count && std::chrono::steady_clock::now() < deadline) {
        if (auto candidate = scheduler.poll()) candidates.push_back(std::move(*candidate));
        else std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return candidates;
}

const eval::EvaluationCandidate* find(
    const std::vector<eval::EvaluationCandidate>& candidates, std::uint64_t node) {
    const auto found = std::find_if(candidates.begin(), candidates.end(),
        [node](const auto& candidate) { return candidate.ticket.node.value == node; });
    return found == candidates.end() ? nullptr : &*found;
}

} // namespace scheduler_test

void scheduler_runs_interactive_work_before_background_work() {
    using namespace scheduler_test;
    eval::EvaluationScheduler scheduler(1U, 8U);
    std::atomic<bool> started{false};
    std::atomic<bool> release{false};
    std::mutex order_mutex;
    std::vector<std::uint64_t> order;
    const auto record = [&](std::uint64_t node) {
        return [&, node] {
            std::lock_guard lock(order_mutex);
            order.push_back(node);
            return output("node-" + std::to_string(node));
        };
    };
    REQUIRE(scheduler.submit(ticket(1U, "gate"), [&] {
        started.store(true);
        REQUIRE(wait_for(release));
        return output("gate");
    }));
    REQUIRE(wait_for(started));
    REQUIRE(scheduler.submit(ticket(2U, "bake-a"), record(2U)));
    REQUIRE(scheduler.submit(ticket(3U, "edit-a"), record(3U), eval::EvaluationPriority::interactive));
    REQUIRE(scheduler.submit(ticket(4U, "bake-b"), record(4U), eval::EvaluationPriority::background));
    REQUIRE(scheduler.submit(ticket(5U, "edit-b"), record(5U), eval::EvaluationPriority::interactive));
    const auto unknown = scheduler.submit(
        ticket(6U, "unknown"), record(6U), static_cast<eval::EvaluationPriority>(9U));
    REQUIRE(!unknown && unknown.error().code == core::ErrorCode::invalid_argument);
    release.store(true);
    REQUIRE(drain(scheduler, 5U).size() == 5U);
    REQUIRE((order == std::vector<std::uint64_t>{3U, 5U, 2U, 4U}));
    REQUIRE(scheduler.outstanding() == 0U);
}

void scheduler_cancellation_never_publishes_cancelled_work() {
    using namespace scheduler_test;
    eval::EvaluationScheduler scheduler(1U, 8U);
    std::atomic<bool> started{false};
    std::atomic<bool> saw_cancellation{false};
    std::atomic<bool> queued_ran{false};
    REQUIRE(scheduler.submit_cancellable(ticket(1U, "running"),
        [&](const eval::EvaluationContext& context) {
            started.store(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!context.cancellation_requested() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            saw_cancellation.store(context.cancellation_requested());
            // A result returned after cancellation must still be withheld.
            return output("late-output");
        }));
    REQUIRE(wait_for(started));
    REQUIRE(scheduler.submit(ticket(2U, "queued-stale"), [&] {
        queued_ran.store(true);
        return output("must-not-run");
    }));
    REQUIRE(scheduler.submit(ticket(3U, "queued-current"), [] { return output("current"); }));
    REQUIRE(scheduler.outstanding() == 3U);
    const auto cancelled = scheduler.cancel([](const eval::EvaluationTicket& candidate) {
        return candidate.dependency_digest != "queued-current";
    });
    REQUIRE(cancelled == 2U);
    REQUIRE(scheduler.cancel({}) == 0U);
    const auto candidates = drain(scheduler, 3U);
    REQUIRE(candidates.size() == 3U);
    REQUIRE(saw_cancellation.load());
    REQUIRE(!queued_ran.load());
    for (const std::uint64_t node : {1U, 2U}) {
        const auto* candidate = find(candidates, node);
        REQUIRE(candidate != nullptr);
        REQUIRE(candidate->receipt.status == eval::EvaluationStatus::stale);
        REQUIRE(!candidate->output.has_value() && candidate->receipt.output_digest.empty());
        REQUIRE(candidate->diagnostic.has_value() &&
                candidate->diagnostic->code == core::ErrorCode::stale_data);
        REQUIRE(eval::validate(candidate->receipt));
    }
    const auto* current = find(candidates, 3U);
    REQUIRE(current != nullptr && current->receipt.status == eval::EvaluationStatus::evaluated);
    REQUIRE(current->output.has_value() && current->output->output_digest == "current");
    REQUIRE(scheduler.outstanding() == 0U);
}

namespace scheduler_test {

// Stands in for a fenced GPU submission: wait() blocks until the test lets
// the "device" finish.
struct FakeDeviceSubmission {
    std::atomic<bool>* waiting = nullptr;
    std::atomic<bool>* finish = nullptr;
    bool device_lost = false;
    std::string product;
    [[nodiscard]] core::Result<void> wait() {
        if (waiting != nullptr) waiting->store(true);
        if (finish != nullptr && !wait_for(*finish))
            return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::invalid_state, "fence timed out"));
        if (device_lost)
            return core::Result<void>::failure(core::Diagnostic(core::ErrorCode::invalid_state, "device lost"));
        return core::Result<void>::success();
    }
};

} // namespace scheduler_test

void device_submission_jobs_wait_off_thread_and_honor_cancellation() {
    using namespace scheduler_test;
    static_assert(eval::WaitableDeviceSubmission<FakeDeviceSubmission>);
    eval::EvaluationScheduler scheduler(1U, 8U);
    std::atomic<int> submissions{0};
    std::atomic<int> collections{0};
    const auto device_job = [&](std::atomic<bool>* waiting, std::atomic<bool>* finish, bool lost) {
        return eval::make_device_submission_evaluation(
            [&, waiting, finish, lost](const eval::EvaluationContext&) {
                ++submissions;
                return core::Result<FakeDeviceSubmission>::success(
                    FakeDeviceSubmission{waiting, finish, lost, "readback"});
            },
            [&](FakeDeviceSubmission& submission, const eval::EvaluationContext&) {
                ++collections;
                return output(submission.product);
            });
    };

    // Completes normally: submit, wait on the worker, collect.
    REQUIRE(scheduler.submit_cancellable(ticket(1U, "normal"), device_job(nullptr, nullptr, false),
                                         eval::EvaluationPriority::interactive));
    auto first = drain(scheduler, 1U);
    REQUIRE(first.size() == 1U && first.front().receipt.status == eval::EvaluationStatus::evaluated);
    REQUIRE(first.front().output->output_digest == "readback");

    // Device loss is a failed candidate, never a product.
    REQUIRE(scheduler.submit_cancellable(ticket(2U, "lost"), device_job(nullptr, nullptr, true)));
    auto lost = drain(scheduler, 1U);
    REQUIRE(lost.size() == 1U && lost.front().receipt.status == eval::EvaluationStatus::failed);
    REQUIRE(!lost.front().output.has_value() && lost.front().diagnostic.has_value());

    // Cancelled while the device works: the wait still completes, but the
    // product is not collected or published.
    std::atomic<bool> waiting{false};
    std::atomic<bool> finish{false};
    REQUIRE(scheduler.submit_cancellable(ticket(3U, "in-flight"), device_job(&waiting, &finish, false)));
    REQUIRE(wait_for(waiting));
    // Queued behind it, so it is cancelled before it is ever submitted.
    REQUIRE(scheduler.submit_cancellable(ticket(4U, "queued"), device_job(nullptr, nullptr, false)));
    REQUIRE(scheduler.cancel([](const eval::EvaluationTicket&) { return true; }) == 2U);
    finish.store(true);
    const auto cancelled = drain(scheduler, 2U);
    REQUIRE(cancelled.size() == 2U);
    for (const auto& candidate : cancelled) {
        REQUIRE(candidate.receipt.status == eval::EvaluationStatus::stale);
        REQUIRE(!candidate.output.has_value());
    }
    REQUIRE(submissions.load() == 3);
    REQUIRE(collections.load() == 1);
    REQUIRE(scheduler.outstanding() == 0U);
}

void corner_attributes_interpolate_and_discrete_layers_invalidate() {
    using namespace carto;
    attributes::AttributeSet source({
        {attributes::AttributeDomain::corner, 2U},
        {attributes::AttributeDomain::face, 2U},
    });
    REQUIRE(source.add_layer(attributes::AttributeLayer{
        {"uv0", attributes::AttributeDomain::corner, attributes::AttributeType::vec2},
        {core::Vec2d{0.0, 0.0}, core::Vec2d{1.0, 1.0}},
    }));
    REQUIRE(source.add_layer(attributes::AttributeLayer{
        {"material_slot", attributes::AttributeDomain::face, attributes::AttributeType::uint32},
        {std::uint32_t{3U}, std::uint32_t{5U}},
    }));
    REQUIRE(source.validate());

    attributes::AttributeTransferPolicy policy;
    policy.default_mode = attributes::TransferMode::invalidate;
    policy.per_layer.emplace("uv0", attributes::TransferMode::interpolate);
    const attributes::TopologyProvenance provenance{
        {{attributes::AttributeDomain::corner, {{0U, 1U}, {1U}}},
         {attributes::AttributeDomain::face, {{0U}, {1U}}}}, {}, {}};
    const auto transferred = attributes::transfer(
        source, provenance, policy);
    REQUIRE(transferred);
    REQUIRE(transferred.value().domain_count(attributes::AttributeDomain::corner) == 2U);
    const auto* uv = transferred.value().find("uv0");
    REQUIRE(uv != nullptr);
    REQUIRE(std::get<core::Vec2d>(uv->values[0]).x == 0.5);
    REQUIRE(std::get<core::Vec2d>(uv->values[0]).y == 0.5);
    const auto* material = transferred.value().find("material_slot");
    REQUIRE(material != nullptr);
    REQUIRE(std::get<std::uint32_t>(material->values[0]) == 0U);

    const attributes::TopologyProvenance created_element_provenance{
        {{attributes::AttributeDomain::corner, {{0U}, {}, {1U}}},
         {attributes::AttributeDomain::face, {{0U}, {1U}}}}, {}, {}};
    const auto invalidated_created = attributes::transfer(
        source, created_element_provenance, attributes::AttributeTransferPolicy{});
    REQUIRE(invalidated_created);
    REQUIRE(invalidated_created.value().domain_count(attributes::AttributeDomain::corner) == 3U);
    const auto* created_uv = invalidated_created.value().find("uv0");
    REQUIRE(created_uv != nullptr);
    REQUIRE(std::get<core::Vec2d>(created_uv->values[1]).x == 0.0);
    REQUIRE(std::get<core::Vec2d>(created_uv->values[1]).y == 0.0);

    attributes::AttributeTransferPolicy unknown_mode = policy;
    unknown_mode.default_mode = static_cast<attributes::TransferMode>(99);
    const auto rejected_mode = attributes::transfer(source, provenance, unknown_mode);
    REQUIRE(!rejected_mode);
    REQUIRE(rejected_mode.error().code == core::ErrorCode::invalid_argument);

    attributes::AttributeTransferPolicy unknown_layer = policy;
    unknown_layer.per_layer.emplace("missing", attributes::TransferMode::preserve);
    const auto rejected_layer = attributes::transfer(source, provenance, unknown_layer);
    REQUIRE(!rejected_layer);
    REQUIRE(rejected_layer.error().code == core::ErrorCode::not_found);

    attributes::AttributeSet wrong_source({{attributes::AttributeDomain::vertex, 1U}});
    const auto wrong_value = wrong_source.add_layer(
        attributes::AttributeLayer{
            {"bad", attributes::AttributeDomain::vertex, attributes::AttributeType::float32},
            {std::uint32_t{1U}},
        });
    REQUIRE(!wrong_value);
}

void weighted_attribute_transfer_uses_geometry_weights_and_explicit_invalidation() {
    using namespace carto;
    attributes::AttributeSet source({{attributes::AttributeDomain::vertex, 2U}});
    REQUIRE(source.add_layer(attributes::AttributeLayer{
        {"scalar", attributes::AttributeDomain::vertex, attributes::AttributeType::float64},
        {0.0, 10.0}}));
    REQUIRE(source.add_layer(attributes::AttributeLayer{
        {"position_like", attributes::AttributeDomain::vertex, attributes::AttributeType::vec2},
        {core::Vec2d{0.0, 4.0}, core::Vec2d{8.0, 12.0}}}));

    attributes::TopologyProvenance provenance;
    provenance.source_indices.emplace(attributes::AttributeDomain::vertex,
        std::vector<std::vector<std::size_t>>{{0U, 1U}, {}});
    provenance.source_weights.emplace(attributes::AttributeDomain::vertex,
        std::vector<std::vector<double>>{{0.75, 0.25}, {}});
    provenance.invalidated_destinations[attributes::AttributeDomain::vertex].insert(1U);
    attributes::AttributeTransferPolicy policy;
    policy.per_layer.emplace("scalar", attributes::TransferMode::interpolate);
    policy.per_layer.emplace("position_like", attributes::TransferMode::interpolate);

    const auto transferred = attributes::transfer(source, provenance, policy);
    REQUIRE(transferred);
    const auto* scalar = transferred.value().find("scalar");
    const auto* position_like = transferred.value().find("position_like");
    REQUIRE(scalar && position_like);
    REQUIRE(std::abs(std::get<double>(scalar->values[0U]) - 2.5) < 1e-12);
    const auto weighted_vec = std::get<core::Vec2d>(position_like->values[0U]);
    REQUIRE(std::abs(weighted_vec.x - 2.0) < 1e-12);
    REQUIRE(std::abs(weighted_vec.y - 6.0) < 1e-12);
    REQUIRE(std::get<double>(scalar->values[1U]) == 0.0);
    const auto invalidated_vec = std::get<core::Vec2d>(position_like->values[1U]);
    REQUIRE(invalidated_vec.x == 0.0 && invalidated_vec.y == 0.0);

    auto invalid_sum = provenance;
    invalid_sum.source_weights[attributes::AttributeDomain::vertex][0U] = {0.25, 0.25};
    REQUIRE(!attributes::transfer(source, invalid_sum, policy));
    auto mismatched_weights = provenance;
    mismatched_weights.source_weights[attributes::AttributeDomain::vertex][0U] = {1.0};
    REQUIRE(!attributes::transfer(source, mismatched_weights, policy));
    auto invalid_destination = provenance;
    invalid_destination.invalidated_destinations[
        attributes::AttributeDomain::vertex].insert(2U);
    REQUIRE(!attributes::transfer(source, invalid_destination, policy));
}

void stable_ids_derive_created_and_deleted_provenance() {
    using namespace carto;
    const attributes::StableTopologySnapshot source{
        {{attributes::AttributeDomain::vertex, {10U, 20U}},
         {attributes::AttributeDomain::face, {100U}}}};
    const attributes::StableTopologySnapshot destination{
        {{attributes::AttributeDomain::vertex, {20U, 30U}},
         {attributes::AttributeDomain::face, {}}}};
    const auto provenance = attributes::derive_provenance(source, destination);
    REQUIRE(provenance);
    REQUIRE(provenance.value().source_indices.at(attributes::AttributeDomain::vertex).size() == 2U);
    REQUIRE(provenance.value().source_indices.at(attributes::AttributeDomain::vertex)[0] ==
            std::vector<std::size_t>{1U});
    REQUIRE(provenance.value().source_indices.at(attributes::AttributeDomain::vertex)[1].empty());
    REQUIRE(provenance.value().source_indices.at(attributes::AttributeDomain::face).empty());

    const attributes::StableTopologySnapshot duplicate_ids{
        {{attributes::AttributeDomain::vertex, {10U, 10U}}}};
    const auto rejected = attributes::derive_provenance(duplicate_ids, destination);
    REQUIRE(!rejected);
    REQUIRE(rejected.error().code == core::ErrorCode::validation_failed);
}

void mesh_kernel_provenance_uses_stable_ids_and_preserves_created_boundaries() {
    using namespace carto;
    geometry::EditableMesh source;
    const auto v0 = source.add_vertex({0.0, 0.0, 0.0});
    const auto v1 = source.add_vertex({1.0, 0.0, 0.0});
    const auto v2 = source.add_vertex({0.0, 1.0, 0.0});
    REQUIRE(v0 && v1 && v2);
    REQUIRE(source.add_face({v0.value(), v1.value(), v2.value()}));

    geometry::EditableMesh destination = source;
    const auto created = destination.add_vertex({0.0, 0.0, 1.0});
    REQUIRE(created);
    const auto snapshot = mesh_attributes::stable_topology_snapshot(destination);
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().element_ids.at(attributes::AttributeDomain::vertex).back() ==
            created.value().value);

    const auto provenance = mesh_attributes::derive_provenance(source, destination);
    REQUIRE(provenance);
    const auto& vertex_mapping = provenance.value().source_indices.at(
        attributes::AttributeDomain::vertex);
    REQUIRE(vertex_mapping.size() == 4U);
    REQUIRE(vertex_mapping.back().empty());
    REQUIRE(provenance.value().source_indices.at(attributes::AttributeDomain::face).size() == 1U);
}

void mesh_receipt_provenance_maps_created_elements_and_rejects_stale_states() {
    using namespace carto;
    auto source_result = geometry::make_plane(2.0, 2.0);
    REQUIRE(source_result);
    geometry::EditableMesh source = source_result.value();
    geometry::EditableMesh destination = source;
    const auto source_face = source.faces_sorted().front().id;
    const auto receipt = destination.extrude_face_with_receipt(source_face, 0.25);
    REQUIRE(receipt);

    const auto provenance = mesh_attributes::provenance_from_receipt(
        source, destination, receipt.value());
    REQUIRE(provenance);
    const auto destination_snapshot = mesh_attributes::stable_topology_snapshot(destination);
    REQUIRE(destination_snapshot);
    const auto source_topology = source.topology();
    REQUIRE(source_topology);
    const auto destination_index = [&destination_snapshot](
        attributes::AttributeDomain domain, std::uint64_t id) {
        const auto& ids = destination_snapshot.value().element_ids.at(domain);
        return static_cast<std::size_t>(std::distance(ids.begin(), std::find(ids.begin(), ids.end(), id)));
    };
    for (const auto& [id, ignored] : receipt.value().vertex_origins) {
        static_cast<void>(ignored);
        const auto index = destination_index(attributes::AttributeDomain::vertex, id.value);
        REQUIRE(index < provenance.value().source_indices.at(attributes::AttributeDomain::vertex).size());
        REQUIRE(!provenance.value().source_indices.at(attributes::AttributeDomain::vertex)[index].empty());
    }
    for (const auto& [id, ignored] : receipt.value().face_origins) {
        static_cast<void>(ignored);
        const auto index = destination_index(attributes::AttributeDomain::face, id.value);
        REQUIRE(!provenance.value().source_indices.at(attributes::AttributeDomain::face)[index].empty());
    }

    attributes::AttributeSet source_attributes({
        {attributes::AttributeDomain::vertex, source.vertex_count()},
        {attributes::AttributeDomain::edge, source_topology.value().edges.size()},
        {attributes::AttributeDomain::face, source.face_count()},
        {attributes::AttributeDomain::corner, source_topology.value().corners.size()},
    });
    REQUIRE(source_attributes.add_layer(attributes::AttributeLayer{
        {"vertex_position", attributes::AttributeDomain::vertex, attributes::AttributeType::vec3},
        {core::Vec3d{0.0, 0.0, 0.0}, core::Vec3d{1.0, 0.0, 0.0},
         core::Vec3d{1.0, 1.0, 0.0}, core::Vec3d{0.0, 1.0, 0.0}},
    }));
    REQUIRE(source_attributes.add_layer(attributes::AttributeLayer{
        {"edge_weight", attributes::AttributeDomain::edge, attributes::AttributeType::float64},
        {1.0, 2.0, 3.0, 4.0},
    }));
    REQUIRE(source_attributes.add_layer(attributes::AttributeLayer{
        {"face_material", attributes::AttributeDomain::face, attributes::AttributeType::uint32},
        {std::uint32_t{7U}},
    }));
    REQUIRE(source_attributes.add_layer(attributes::AttributeLayer{
        {"corner_uv", attributes::AttributeDomain::corner, attributes::AttributeType::vec2},
        {core::Vec2d{0.0, 0.0}, core::Vec2d{1.0, 0.0},
         core::Vec2d{1.0, 1.0}, core::Vec2d{0.0, 1.0}},
    }));
    REQUIRE(source_attributes.validate());
    attributes::AttributeTransferPolicy policy;
    policy.per_layer.emplace("vertex_position", attributes::TransferMode::interpolate);
    policy.per_layer.emplace("edge_weight", attributes::TransferMode::duplicate);
    policy.per_layer.emplace("face_material", attributes::TransferMode::duplicate);
    policy.per_layer.emplace("corner_uv", attributes::TransferMode::interpolate);
    const auto transferred = attributes::transfer(
        source_attributes, provenance.value(), policy);
    REQUIRE(transferred);
    REQUIRE(transferred.value().domain_count(attributes::AttributeDomain::vertex) ==
            destination.vertex_count());
    REQUIRE(transferred.value().domain_count(attributes::AttributeDomain::face) ==
            destination.face_count());

    geometry::EditableMesh stale_destination = destination;
    const auto first_destination_vertex = stale_destination.vertices_sorted().front();
    REQUIRE(stale_destination.set_vertex_position(
        first_destination_vertex.id, first_destination_vertex.position + core::Vec3d{0.01, 0.0, 0.0}));
    const auto stale = mesh_attributes::provenance_from_receipt(
        source, stale_destination, receipt.value());
    REQUIRE(!stale);
    REQUIRE(stale.error().code == core::ErrorCode::stale_data);

    auto forged = receipt.value();
    REQUIRE(!forged.vertex_origins.empty());
    forged.vertex_origins.begin()->second.source_ids.front() = 999999U;
    const auto rejected_forgery = mesh_attributes::provenance_from_receipt(
        source, destination, forged);
    REQUIRE(!rejected_forgery);
    REQUIRE(rejected_forgery.error().code == core::ErrorCode::validation_failed);
}

} // namespace

int main() {
    try {
        graph_rejects_cycles_and_preserves_deterministic_order();
        graph_codec_preserves_exact_unsigned_revisions_across_locales();
        graph_admits_large_fanout_and_rejects_a_late_competing_input();
        cache_and_publication_gate_reject_stale_worker_results();
        scheduler_is_bounded_and_only_returns_candidates();
        scheduler_shutdown_rejects_new_work_and_preserves_failure_receipts();
        scheduler_runs_interactive_work_before_background_work();
        scheduler_cancellation_never_publishes_cancelled_work();
        device_submission_jobs_wait_off_thread_and_honor_cancellation();
        corner_attributes_interpolate_and_discrete_layers_invalidate();
        weighted_attribute_transfer_uses_geometry_weights_and_explicit_invalidation();
        stable_ids_derive_created_and_deleted_provenance();
        mesh_kernel_provenance_uses_stable_ids_and_preserves_created_boundaries();
        mesh_receipt_provenance_maps_created_elements_and_rejects_stale_states();
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
