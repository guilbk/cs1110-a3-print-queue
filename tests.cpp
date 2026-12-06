#include "planner.hpp"
#include "report.hpp"

#include <iostream>
#include <sstream>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, std::string_view name) {
    if (!condition) {
        std::cerr << "FAIL: " << name << '\n';
        ++failures;
    }
}

void test_small_job() {
    const std::vector<Job> jobs{{1, 4, 2, true, Priority::normal}};
    const auto plan = make_plan(jobs, 10);
    expect(plan.scheduled.size() == 1, "one job scheduled");
    expect(plan.remaining_sheets == 6, "four sheets used");
    const auto report = summarize(plan, 200'000);
    expect(report.total_sheets == 4, "report sheet total");
    expect(report.total_cost_micros == 800'000, "report cost total");
}

void test_bad_job_and_exact_budget() {
    const std::vector<Job> jobs{
        {11, 0, 1, false, Priority::urgent},
        {12, 2, 1, false, Priority::normal},
    };
    std::ostringstream log;
    const auto plan = make_plan(jobs, 2, {LogLevel::info, &log});
    expect(plan.invalid == std::vector<int>{11}, "zero pages is invalid");
    expect(plan.scheduled.size() == 1, "exact budget fits");
    expect(plan.remaining_sheets == 0, "no sheets left");
    expect(log.str().find("WARN event=invalid_job job_id=11") != std::string::npos,
           "invalid-job diagnostic includes ID");
}

std::vector<int> scheduled_ids(const Plan& plan) {
    std::vector<int> ids;
    for (const auto& job : plan.scheduled) {
        ids.push_back(job.id);
    }
    return ids;
}

void test_job_limits() {
    expect(valid_job({21, 1, 1, false, Priority::normal}), "limits: 1 page, 1 copy is valid");
    expect(valid_job({22, 100, 50, false, Priority::normal}), "limits: 100 pages, 50 copies is valid");
    expect(!valid_job({23, 1, 0, false, Priority::normal}), "limits: 0 copies is invalid");
    expect(!valid_job({24, 1, 51, false, Priority::normal}), "limits: 51 copies is invalid");
    expect(!valid_job({25, 101, 1, false, Priority::normal}), "limits: 101 pages is invalid");
}

void test_invalid_jobs_in_arrival_order() {
    const std::vector<Job> jobs{
        {31, 1, 51, false, Priority::urgent},
        {32, 2, 1, false, Priority::normal},
        {33, 0, 1, false, Priority::normal},
        {34, 1, 50, false, Priority::normal},
    };
    const auto plan = make_plan(jobs, 100);
    expect(plan.invalid == std::vector<int>{31, 33}, "limits: invalid IDs in arrival order");
    expect(scheduled_ids(plan) == std::vector<int>{32, 34}, "limits: 50 copies gets scheduled");
    expect(plan.remaining_sheets == 48, "limits: invalid jobs use no paper");
}

void test_duplex_sheets() {
    expect(required_sheets({41, 5, 2, true, Priority::normal}) == 6, "duplex: 2 copies of 5 pages = 6 sheets");
    expect(required_sheets({42, 3, 2, true, Priority::normal}) == 4, "duplex: 2 copies of 3 pages = 4 sheets");
    expect(required_sheets({43, 1, 3, true, Priority::normal}) == 3, "duplex: 3 copies of 1 page = 3 sheets");
    expect(required_sheets({44, 4, 2, true, Priority::normal}) == 4, "duplex: even pages, 2 copies = 4 sheets");
    expect(required_sheets({45, 5, 2, false, Priority::normal}) == 10, "simplex: 2 copies of 5 pages = 10 sheets");
}

void test_urgent_first_then_arrival_order() {
    const std::vector<Job> jobs{
        {51, 1, 1, false, Priority::normal},
        {52, 1, 1, false, Priority::urgent},
        {53, 1, 1, false, Priority::normal},
        {54, 1, 1, false, Priority::urgent},
    };
    const auto plan = make_plan(jobs, 10);
    expect(scheduled_ids(plan) == std::vector<int>{52, 54, 51, 53},
           "priority: urgent first, arrival order inside each priority");
}

void test_urgent_gets_last_sheets() {
    const std::vector<Job> jobs{
        {61, 3, 1, false, Priority::normal},
        {62, 3, 1, false, Priority::urgent},
    };
    const auto plan = make_plan(jobs, 3);
    expect(scheduled_ids(plan) == std::vector<int>{62}, "priority: urgent job takes the paper");
    expect(plan.deferred == std::vector<int>{61}, "priority: normal job is deferred");
}

void test_deferred_job_does_not_stop_planning() {
    const std::vector<Job> jobs{
        {71, 5, 1, false, Priority::normal},
        {72, 9, 1, false, Priority::normal},
        {73, 3, 1, false, Priority::normal},
        {74, 4, 1, false, Priority::normal},
    };
    const auto plan = make_plan(jobs, 8);
    expect(scheduled_ids(plan) == std::vector<int>{71, 73}, "budget: smaller job after a deferred one fits");
    expect(plan.deferred == std::vector<int>{72, 74}, "budget: deferred IDs in order of consideration");
    expect(plan.remaining_sheets == 0, "budget: exact remainder used");
}

void test_totals_count_only_scheduled() {
    const std::vector<Job> jobs{
        {91, 4, 1, false, Priority::normal},
        {92, 20, 1, false, Priority::normal},
    };
    const auto plan = make_plan(jobs, 5);
    const auto report = summarize(plan, 300'000);
    expect(report.lines.size() == 1, "totals: one report line");
    expect(report.total_sheets == 4, "totals: deferred sheets not counted");
    expect(report.total_cost_micros == 1'200'000, "totals: deferred cost not counted");
}

void test_large_cost_fits_64_bits() {
    const Plan plan{{{81, 3200}, {82, 4}}, {}, {}, 796};
    const auto report = summarize(plan, 1'000'000);
    expect(report.lines[0].cost_micros == 3'200'000'000LL, "cost: 3200 sheets at 1 000 000");
    expect(report.total_cost_micros == 3'204'000'000LL, "cost: large total");

    const Plan max_plan{{{83, 5000}}, {}, {}, 0};
    const auto max_report = summarize(max_plan, 1'000'000);
    expect(max_report.total_cost_micros == 5'000'000'000LL, "cost: max budget at max price");
}

void test_busy_plan_to_report() {
    const std::vector<Job> jobs{
        {201, 6, 1, false, Priority::normal},
        {202, 3, 2, true, Priority::urgent},
        {203, 1, 50, false, Priority::normal},
        {204, 1, 1, false, Priority::normal},
    };
    const auto plan = make_plan(jobs, 8);
    const auto report = summarize(plan, 200'000);
    const std::string expected =
        "Job 202 | sheets=4 | cost_micros=800000\n"
        "Job 204 | sheets=1 | cost_micros=200000\n"
        "Deferred: 201 203\n"
        "Invalid:\n"
        "Total sheets: 5\n"
        "Remaining sheets: 3\n"
        "Total cost (micro-UAH): 1000000\n";
    expect(render_report(plan, report) == expected, "end-to-end: busy report");
}

void test_bulk_plan_to_report() {
    const std::vector<Job> jobs{
        {301, 80, 40, false, Priority::normal},
        {302, 4, 2, true, Priority::normal},
    };
    const auto plan = make_plan(jobs, 4'000);
    const auto report = summarize(plan, 1'000'000);
    const std::string expected =
        "Job 301 | sheets=3200 | cost_micros=3200000000\n"
        "Job 302 | sheets=4 | cost_micros=4000000\n"
        "Deferred:\n"
        "Invalid:\n"
        "Total sheets: 3204\n"
        "Remaining sheets: 796\n"
        "Total cost (micro-UAH): 3204000000\n";
    expect(render_report(plan, report) == expected, "end-to-end: bulk report");
}

void test_debug_record_by_level() {
    const std::vector<Job> jobs{
        {401, 6, 1, false, Priority::normal},
        {402, 3, 2, true, Priority::urgent},
        {403, 0, 1, false, Priority::normal},
    };
    std::ostringstream debug_log;
    std::ostringstream info_log;
    std::ostringstream off_log;
    const auto debug_plan = make_plan(jobs, 8, {LogLevel::debug, &debug_log});
    const auto info_plan = make_plan(jobs, 8, {LogLevel::info, &info_log});
    const auto off_plan = make_plan(jobs, 8, {LogLevel::off, &off_log});

    expect(debug_log.str().find("DEBUG event=job_considered job_id=402 priority=urgent sheets=4 remaining=8")
               != std::string::npos,
           "log: debug shows job_considered with ID, priority, sheets and budget");
    expect(debug_log.str().find("DEBUG event=job_considered job_id=401 priority=normal sheets=6 remaining=4")
               != std::string::npos,
           "log: debug shows the normal job after the urgent one");
    expect(info_log.str().find("DEBUG") == std::string::npos, "log: info has no DEBUG records");
    expect(info_log.str().find("INFO event=job_scheduled job_id=402") != std::string::npos,
           "log: info keeps INFO records");
    expect(off_log.str().empty(), "log: off is silent");

    const auto debug_report = render_report(debug_plan, summarize(debug_plan, 200'000));
    expect(render_report(info_plan, summarize(info_plan, 200'000)) == debug_report,
           "log: info and debug give the same plan and report");
    expect(render_report(off_plan, summarize(off_plan, 200'000)) == debug_report,
           "log: off and debug give the same plan and report");
}

}

int main() {
    test_small_job();
    test_bad_job_and_exact_budget();
    test_job_limits();
    test_invalid_jobs_in_arrival_order();
    test_duplex_sheets();
    test_urgent_first_then_arrival_order();
    test_urgent_gets_last_sheets();
    test_deferred_job_does_not_stop_planning();
    test_totals_count_only_scheduled();
    test_large_cost_fits_64_bits();
    test_busy_plan_to_report();
    test_bulk_plan_to_report();
    test_debug_record_by_level();
    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "All checks passed\n";
    return 0;
}
