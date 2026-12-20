#pragma once
#include "dpf/ecu_probe.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstring>
inline constexpr size_t kEcuReportCapacity = 10240;
inline bool ecu_report_ready(const dpf::ecu::Snapshot& state) {
    return state.phase >= dpf::ecu::Phase::Complete && state.phase <= dpf::ecu::Phase::Cancelled &&
        (!state.automatic || state.phase == dpf::ecu::Phase::Complete);
}
inline bool format_ecu_report(const dpf::ecu::Snapshot& state, uint64_t uptime, char* output, size_t capacity) {
    if (!output || !capacity) return false;
    output[0] = 0;
    if (!ecu_report_ready(state) ||
        state.record_count > state.records.size() || !std::memchr(state.message, 0, sizeof(state.message))) return false;
    for (size_t i = 0; i < state.record_count; ++i)
        if (!dpf::elm::command_text(state.records[i].command) ||
            !std::memchr(state.records[i].raw, 0, sizeof(state.records[i].raw))) return false;
    struct Writer {
        char* buffer; size_t capacity, used = 0; bool ok = true;
        void append(const char* format, ...) {
            if (!ok) return;
            va_list args; va_start(args, format);
            const int count = std::vsnprintf(buffer + used, capacity - used, format, args); va_end(args);
            if (count < 0 || static_cast<size_t>(count) >= capacity - used) { ok = false; buffer[0] = 0; }
            else used += static_cast<size_t>(count);
        }
        void quoted(const char* text) {
            append("\"");
            for (; *text; ++text) {
                const auto byte = static_cast<unsigned char>(*text);
                if (byte == '"' || byte == '\\') append("\\%c", byte);
                else if (byte == '\n') append("\\n");
                else if (byte == '\r') append("\\r");
                else if (byte == '\t') append("\\t");
                else if (byte < 0x20 || byte >= 0x7f) append("\\u%04x", byte);
                else append("%c", byte);
            }
            append("\"");
        }
    } writer{output, capacity};
    writer.append("{\"schema\":1,\"firmware\":\"0.9.22\",\"mode\":\"ECU_READ_ONLY_CAPTURE\","
        "\"candidate_transport\":\"11bit_500k_7E0_7E8\",\"software_reference\":\"04L906027Q/9500\","
        "\"hardware_reference\":\"04L907309P/H26\",\"odx_reference\":\"EV_ECM20TDI01104L906027Q/005003\","
        "\"phase\":%u,\"step\":%u,\"identity_matched\":%s,\"automatic\":%s,\"dpf_validated\":false,"
        "\"dpf_positive_replies\":%u,\"dpf_negative_replies\":%u,\"dpf_no_data\":%u,\"uptime_ms\":%llu,\"message\":",
        static_cast<unsigned>(state.phase), static_cast<unsigned>(state.step), state.identity_matched ? "true" : "false",
        state.automatic ? "true" : "false",
        static_cast<unsigned>(state.dpf_positive_replies), static_cast<unsigned>(state.dpf_negative_replies),
        static_cast<unsigned>(state.dpf_no_data),
        static_cast<unsigned long long>(uptime));
    writer.quoted(state.message);
    writer.append(",\"dpf_candidate_count\":%u,\"records\":[", state.automatic ? dpf::ecu::kAutoDpfCandidates : dpf::ecu::kManualDpfCandidates);
    for (size_t i = 0; i < state.record_count; ++i) {
        const auto& record = state.records[i];
        writer.append("%s{\"command\":", i ? "," : ""); writer.quoted(dpf::elm::command_text(record.command));
        if (record.command == dpf::elm::Command::DpfMqbSootCalculated ||
            record.command == dpf::elm::Command::DpfMqbSootMeasured ||
            record.command == dpf::elm::Command::DpfMqbDistance ||
            record.command == dpf::elm::Command::DpfMqbTime || record.command == dpf::elm::Command::DpfOutletTemperature)
            writer.append(",\"candidate_formula_unverified\":true");
        writer.append(",\"did\":%u,\"framing_status\":%u,\"timestamp_ms\":%llu,\"raw\":",
            dpf::ecu::command_did(record.command), static_cast<unsigned>(record.status), static_cast<unsigned long long>(record.timestamp_ms));
        writer.quoted(record.raw);
        dpf::elm::Reply raw;
        raw.status = record.status; raw.length = std::strlen(record.raw);
        std::memcpy(raw.text, record.raw, raw.length+1);
        const auto parsed = dpf::ecu::parse_can_reply(raw, dpf::ecu::command_did(record.command));
        const char* kind = record.status == dpf::elm::ReplyStatus::NoData ? "no_data" :
            parsed.kind == dpf::ecu::ReplyKind::Positive ? "positive" :
            parsed.kind == dpf::ecu::ReplyKind::Negative ? "negative" :
            parsed.kind == dpf::ecu::ReplyKind::Pending ? "pending" : "invalid";
        writer.append(",\"uds_kind\":\"%s\",\"nrc\":%u,\"nrc_hex\":\"%02X\",\"pending_count\":%u}",
            kind, static_cast<unsigned>(parsed.nrc), static_cast<unsigned>(parsed.nrc), static_cast<unsigned>(parsed.pending_count));
    }
    writer.append("]}"); return writer.ok;
}
