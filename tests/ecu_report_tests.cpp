#include "ecu_report.hpp"
#include <cassert>
#include <cstring>
#include <cstdio>
int main() {
    dpf::ecu::Snapshot state;
    char output[kEcuReportCapacity];
    assert(!format_ecu_report(state, 0, output, sizeof(output)));
    state.phase = dpf::ecu::Phase::Complete;
    state.identity_matched = true; state.record_count = 1;
    state.records[0].command = dpf::elm::Command::EcuPartNumber;
    std::strcpy(state.records[0].raw, "7E8\n\"\\");
    assert(format_ecu_report(state, 1000, output, sizeof(output)));
    assert(std::strstr(output, "\"dpf_validated\":false"));
    assert(std::strstr(output, "\"identity_matched\":true"));
    assert(std::strstr(output, "7E8\\n\\\"\\\\"));
    assert(std::strstr(output, "22F187"));
    state.automatic = true; state.phase = dpf::ecu::Phase::Cancelled;
    assert(!format_ecu_report(state, 0, output, sizeof(output))); // Preserve prior report across auto-live link failures.
    state.automatic = false;
    assert(format_ecu_report(state, 0, output, sizeof(output))); // Explicit manual failure is useful evidence.
    state.phase = dpf::ecu::Phase::Complete;
    state.records[0].command = dpf::elm::Command::DpfSootCalculated;
    state.records[0].status = dpf::elm::ReplyStatus::Success;
    std::strcpy(state.records[0].raw, "7E8037F2278\n7E8037F2231");
    state.dpf_negative_replies = 1;
    assert(format_ecu_report(state, 0, output, sizeof(output)));
    assert(std::strstr(output, "\"uds_kind\":\"negative\"") && std::strstr(output, "\"nrc_hex\":\"31\""));
    assert(std::strstr(output, "\"pending_count\":1") && std::strstr(output, "\"dpf_negative_replies\":1"));
    assert(!format_ecu_report(state, 0, output, 30) && output[0] == 0);
    state.record_count = static_cast<uint8_t>(state.records.size());
    for (auto& record : state.records) {
        record.command = dpf::elm::Command::DpfMqbSootCalculated;
        std::memset(record.raw, 'A', dpf::elm::kMaxReplyBytes);
        record.raw[dpf::elm::kMaxReplyBytes] = 0;
    }
    assert(format_ecu_report(state, 0, output, sizeof(output)));
    assert(std::strstr(output, "222609"));
    assert(std::strstr(output, "\"candidate_formula_unverified\":true") && std::strstr(output, "\"dpf_candidate_count\":17"));
    ++state.record_count;
    assert(!format_ecu_report(state, 0, output, sizeof(output)));
    state.record_count = 1;
    std::memset(state.records[0].raw, 'A', sizeof(state.records[0].raw));
    assert(!format_ecu_report(state, 0, output, sizeof(output)));
    std::puts("PASS: bounded ECU JSON, escaping, no truncated success and explicit validation flags");
}
