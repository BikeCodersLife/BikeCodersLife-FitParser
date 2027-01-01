// Test helper for --strip-health (not shipped in the release archive).
//
//   health-fit-tool rich <out.fit>   FIT that carries EVERY field of EVERY message
//                                    of the SDK profile, developer fields (CORE
//                                    body temperature, power) on records, laps and
//                                    the session, and an event for every event type
//   health-fit-tool gear <out.fit>  small ride with Di2/AXS gear change events (2 front, 3 rear,
//                                    one rear change with the size only, one unrelated event)
//   health-fit-tool zones <out.fit> small Garmin-style ride with the rider's zones: zones_target (7), a
//                                    session-level time_in_zone (216) and a lap-level one that must lose
//   health-fit-tool zones-rider <out.fit> the same, with a rider profile (3): 72.5 kg, 182 cm, resting 48
//   health-fit-tool zones-gap <out.fit> the same, with an invalid value in the middle of the heart rate limits
//   health-fit-tool dump <in.fit>    one line per message: number, fields, developer
//                                    field count (expanded component fields skipped)
//
// tests/run_tests.sh checks the dump of the stripped file against
// docs/health-strip-table.tsv.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <fit_decode.hpp>
#include <fit_developer_data_id_mesg.hpp>
#include <fit_developer_field.hpp>
#include <fit_encode.hpp>
#include <fit_field_description_mesg.hpp>
#include <fit_mesg.hpp>
#include <fit_mesg_listener.hpp>
#include <fit_profile.hpp>
#include <fit_event_mesg.hpp>
#include <fit_file_id_mesg.hpp>
#include <fit_record_mesg.hpp>
#include <fit_time_in_zone_mesg.hpp>
#include <fit_zones_target_mesg.hpp>
#include <fit_user_profile_mesg.hpp>

namespace {

constexpr uint32_t kStart = 1100000000; // FIT epoch seconds

// Fill every field of the message with a plausible non-invalid value.
void fillAll(fit::Mesg& mesg, uint32_t timestamp) {
    const fit::Profile::MESG* profile = fit::Profile::GetMesg(mesg.GetNum());
    for (int i = 0; i < profile->numFields; ++i) {
        const fit::Profile::FIELD& f = profile->fields[i];
        fit::Field* field = mesg.AddField(f.num);
        if (field == nullptr) {
            continue;
        }
        if (f.num == 253) {
            field->SetUINT32Value(timestamp);
        } else if ((f.type & FIT_BASE_TYPE_NUM_MASK) == (FIT_BASE_TYPE_STRING & FIT_BASE_TYPE_NUM_MASK)) {
            field->SetSTRINGValue(L"x");
        } else {
            field->SetFLOAT64Value(1.0);
        }
    }
}

// Small deterministic ride for the gearEvents JSON key. Gear changes carry the
// packed gear_change_data (field 3) the way head units write it; the SDK decoder
// expands it into fields 9-12. Byte order of the packed value: rear_gear_num,
// rear_gear, front_gear_num, front_gear (least significant first).
int makeGear(const std::string& path) {
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return 2;
    }
    fit::Encode encode(fit::ProtocolVersion::V20);
    encode.Open(file);

    fit::FileIdMesg fileId;
    fileId.SetType(FIT_FILE_ACTIVITY);
    fileId.SetManufacturer(1);
    fileId.SetTimeCreated(kStart);
    encode.Write(fileId);

    for (int i = 0; i < 60; ++i) {
        fit::RecordMesg rec;
        rec.SetTimestamp(kStart + i);
        rec.SetPositionLat(626000000 + i * 1000);
        rec.SetPositionLong(60000000 + i * 1500);
        encode.Write(rec);
    }

    struct Change { uint32_t t; FIT_EVENT event; uint32_t packed; };
    auto pack = [](uint32_t rearNum, uint32_t rear, uint32_t frontNum, uint32_t front) {
        return rearNum | (rear << 8) | (frontNum << 16) | (front << 24);
    };
    const Change changes[] = {
        {kStart + 5, FIT_EVENT_REAR_GEAR_CHANGE, pack(5, 17, 2, 50)},   // rear 17T (5th), front 50T (2nd)
        {kStart + 12, FIT_EVENT_REAR_GEAR_CHANGE, pack(4, 15, 2, 50)},
        {kStart + 20, FIT_EVENT_FRONT_GEAR_CHANGE, pack(0, 0, 1, 34)},  // front down to 34T (inner), rear unknown
        {kStart + 33, FIT_EVENT_REAR_GEAR_CHANGE, pack(0, 13, 0, 0)},   // rear size only, no gear numbers
        {kStart + 41, FIT_EVENT_FRONT_GEAR_CHANGE, pack(0, 0, 2, 50)},  // front back up to 50T
    };
    for (const Change& c : changes) {
        fit::EventMesg event;
        event.SetTimestamp(c.t);
        event.SetEvent(c.event);
        event.SetEventType(FIT_EVENT_TYPE_MARKER);
        event.SetGearChangeData(c.packed);
        encode.Write(event);
    }
    // not a gear event: timer stop, must not appear in gearEvents
    fit::EventMesg timer;
    timer.SetTimestamp(kStart + 50);
    timer.SetEvent(FIT_EVENT_TIMER);
    timer.SetEventType(FIT_EVENT_TYPE_STOP);
    encode.Write(timer);

    return encode.Close() ? 0 : 3;
}

// Small deterministic ride with zone messages for the JSON `zones` key and the strip modes. The session-level
// time_in_zone (FTP 255, max HR 188, 6 HR limits, 10 power slots with 2 invalid at the end) wins over zones_target (FTP 250, max 190,
// threshold 170, which fills the missing threshold) and over the lap-level time_in_zone (999 W, threshold 160,
// 3 limits), which only counts when nothing else has the value.
int makeZones(const std::string& path, bool hrGap = false, bool rider = false) {
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return 2;
    }
    fit::Encode encode(fit::ProtocolVersion::V20);
    encode.Open(file);

    fit::FileIdMesg fileId;
    fileId.SetType(FIT_FILE_ACTIVITY);
    fileId.SetManufacturer(1);
    fileId.SetTimeCreated(kStart);
    encode.Write(fileId);

    for (int i = 0; i < 60; ++i) {
        fit::RecordMesg rec;
        rec.SetTimestamp(kStart + i);
        rec.SetPositionLat(626000000 + i * 1000);
        rec.SetPositionLong(60000000 + i * 1500);
        rec.SetHeartRate(140 + i % 10);
        rec.SetPower(200 + i % 20);
        encode.Write(rec);
    }

    if (rider) {
        fit::UserProfileMesg profile;
        profile.SetWeight(72.5);
        profile.SetHeight(1.82);
        profile.SetRestingHeartRate(48);
        encode.Write(profile);
    }

    fit::ZonesTargetMesg target;
    target.SetMaxHeartRate(190);
    target.SetThresholdHeartRate(170);
    target.SetFunctionalThresholdPower(250);
    encode.Write(target);

    fit::TimeInZoneMesg lap;
    lap.SetTimestamp(kStart + 30);
    lap.SetReferenceMesg(FIT_MESG_NUM_LAP);
    lap.SetReferenceIndex(0);
    lap.SetFunctionalThresholdPower(999);
    lap.SetThresholdHeartRate(160);
    for (FIT_UINT8 i = 0; i < 3 && !hrGap; ++i) {
        lap.SetHrZoneHighBoundary(i, static_cast<FIT_UINT8>(100 + i * 10));
    }
    encode.Write(lap);

    fit::TimeInZoneMesg session;
    session.SetTimestamp(kStart + 59);
    session.SetReferenceMesg(FIT_MESG_NUM_SESSION);
    session.SetReferenceIndex(0);
    session.SetFunctionalThresholdPower(255);
    session.SetMaxHeartRate(188);
    // the real Edge 1030 Plus layout: N+1 heart rate limits, entry [0] is the top of zone 0
    const FIT_UINT8 hr[] = {94, 113, 132, 150, 169, 188};
    for (FIT_UINT8 i = 0; i < 6; ++i) {
        // gap mode: an invalid value in the MIDDLE of the heart rate list drops that whole list
        session.SetHrZoneHighBoundary(i, hrGap && i == 2 ? FIT_UINT8_INVALID : hr[i]);
    }
    // power: a fixed 10-slot list, zone 0 entry, 7 zones (4000 = open top) and 2 empty trailing slots
    const FIT_UINT16 power[] = {0, 127, 167, 212, 239, 284, 376, 4000, FIT_UINT16_INVALID, FIT_UINT16_INVALID};
    for (FIT_UINT8 i = 0; i < 10; ++i) {
        session.SetPowerZoneHighBoundary(i, power[i]);
    }
    encode.Write(session);

    return encode.Close() ? 0 : 3;
}

int makeRich(const std::string& path) {
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return 2;
    }
    fit::Encode encode(fit::ProtocolVersion::V20);
    encode.Open(file);

    fit::Mesg fileId(fit::Profile::GetMesg(FIT_MESG_NUM_FILE_ID)->num);
    fillAll(fileId, kStart);
    fileId.SetFieldUINT8Value(0, FIT_FILE_ACTIVITY);
    encode.Write(fileId);

    fit::DeveloperDataIdMesg devId;
    for (FIT_UINT8 i = 0; i < 16; ++i) {
        devId.SetApplicationId(i, i + 1);
    }
    devId.SetDeveloperDataIndex(0);
    devId.SetApplicationVersion(1);
    encode.Write(devId);

    fit::FieldDescriptionMesg coreTemp;
    coreTemp.SetDeveloperDataIndex(0);
    coreTemp.SetFieldDefinitionNumber(0);
    coreTemp.SetFitBaseTypeId(FIT_BASE_TYPE_FLOAT32);
    coreTemp.SetFieldName(0, L"core_temperature");
    coreTemp.SetUnits(0, L"C");
    coreTemp.SetNativeMesgNum(FIT_MESG_NUM_RECORD);
    encode.Write(coreTemp);

    fit::FieldDescriptionMesg devPower;
    devPower.SetDeveloperDataIndex(0);
    devPower.SetFieldDefinitionNumber(1);
    devPower.SetFitBaseTypeId(FIT_BASE_TYPE_UINT16);
    devPower.SetFieldName(0, L"Power");
    devPower.SetUnits(0, L"watts");
    devPower.SetNativeMesgNum(FIT_MESG_NUM_RECORD);
    encode.Write(devPower);

    // The track: 30 one-second records, every record field filled, then the
    // position / time / distance / speed set to a known track.
    for (int i = 0; i < 30; ++i) {
        fit::Mesg rec(FIT_MESG_NUM_RECORD);
        fillAll(rec, kStart + i);
        rec.SetFieldSINT32Value(fit::RecordMesg::FieldDefNum::PositionLat, 626000000 + i * 1000);
        rec.SetFieldSINT32Value(fit::RecordMesg::FieldDefNum::PositionLong, 60000000 + i * 1500);
        rec.SetFieldUINT8Value(fit::RecordMesg::FieldDefNum::HeartRate, 140 + i);
        rec.SetFieldUINT16Value(fit::RecordMesg::FieldDefNum::Power, 200 + i);
        rec.SetFieldUINT8Value(fit::RecordMesg::FieldDefNum::Cadence, 90);
        fit::DeveloperField core(coreTemp, devId);
        core.AddValue(38.5);
        rec.AddDeveloperField(core);
        fit::DeveloperField dpow(devPower, devId);
        dpow.AddValue(250.0);
        rec.AddDeveloperField(dpow);
        encode.Write(rec);
    }

    // one event per event type, data filled (alert events carry thresholds)
    for (int ev = 0; ev < 256; ++ev) {
        fit::Mesg event(FIT_MESG_NUM_EVENT);
        fillAll(event, kStart + 5);
        event.SetFieldENUMValue(0, static_cast<FIT_ENUM>(ev));
        event.SetFieldUINT32Value(3, 150);
        encode.Write(event);
    }

    // laps, session, activity, and one message of every other kind in the profile
    for (int i = 0; i < fit::Profile::MESGS; ++i) {
        const fit::Profile::MESG& m = fit::Profile::mesgs[i];
        if (m.num == FIT_MESG_NUM_FILE_ID || m.num == FIT_MESG_NUM_RECORD || m.num == FIT_MESG_NUM_EVENT
            || m.num == FIT_MESG_NUM_DEVELOPER_DATA_ID || m.num == FIT_MESG_NUM_FIELD_DESCRIPTION
            || m.num == FIT_MESG_NUM_PAD) {
            continue;
        }
        fit::Mesg mesg(m.num);
        fillAll(mesg, kStart + 60);
        if (m.num == FIT_MESG_NUM_LAP || m.num == FIT_MESG_NUM_SESSION) {
            fit::DeveloperField core(coreTemp, devId);
            core.AddValue(38.5);
            mesg.AddDeveloperField(core);
        }
        encode.Write(mesg);
    }

    if (!encode.Close()) {
        return 3;
    }
    return 0;
}

class DumpListener : public fit::MesgListener {
public:
    void OnMesg(fit::Mesg& mesg) override {
        std::cout << "mesg " << mesg.GetNum() << " " << mesg.GetName() << " fields";
        const int n = mesg.GetNumFields();
        for (int i = 0; i < n; ++i) {
            const fit::Field* f = mesg.GetFieldByIndex(static_cast<FIT_UINT16>(i));
            if (f == nullptr || f->GetIsExpanded()) {
                continue;
            }
            std::cout << " " << static_cast<int>(f->GetNum());
        }
        std::cout << " dev " << mesg.GetNumDevFields();
        if (mesg.GetNum() == FIT_MESG_NUM_EVENT) {
            const fit::Field* e = mesg.GetField(static_cast<FIT_UINT8>(0));
            if (e != nullptr && e->GetNumValues() > 0) {
                std::cout << " event " << static_cast<int>(e->GetENUMValue());
            }
        }
        std::cout << "\n";
    }
};

int dump(const std::string& path) {
    std::fstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return 2;
    }
    fit::Decode decode;
    if (!decode.IsFIT(file) || !decode.CheckIntegrity(file)) {
        std::cerr << "not a valid FIT file\n";
        return 3;
    }
    file.clear();
    file.seekg(0, std::ios::beg);
    DumpListener listener;
    if (!decode.Read(file, listener)) {
        return 4;
    }
    return 0;
}

// checktable <tsv>: the table against the SDK profile itself.
//  - every KEEP row exists in the profile with that number and name
//  - every message of the profile has a decision, every field of a kept message has a row
//  - no KEEP row looks like health data (hard-coded deny list, independent of the table)
//  - the --strip-hr column (9th): keeps a superset of --strip-health, and no hr KEEP row looks like
//    heart rate or other body data (a second, shorter deny list: power and cadence may stay)
//  - the --strip-power column (10th): keeps a superset of --strip-health, and no power KEEP row looks like
//    power, cadence or weight (a third deny list: heart rate and HRV may stay); a whole message may differ
//    from --strip-health only when it is heart rate data (hrv)
int checkTable(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return 2;
    }
    struct Row { std::string kind, mname, fname, dec, hr, power; int mnum, fnum; };
    std::vector<Row> rows;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> c;
        std::size_t start = 0;
        for (;;) {
            const std::size_t tab = line.find('\t', start);
            c.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
        if (c.size() != 10) { std::cerr << "bad row (need 10 columns): " << line << "\n"; return 3; }
        rows.push_back({c[0], c[2], c[4], c[6], c[8], c[9], std::stoi(c[1]), c[3].empty() ? -1 : std::stoi(c[3])});
    }
    int errors = 0;
    auto err = [&](const std::string& m) { std::cerr << "ERROR: " << m << "\n"; ++errors; };
    // whole "_" separated words that must never be KEPT, and substrings that must never appear
    static const char* denyWords[] = {"hr", "hrv", "power", "cadence", "calories", "stress", "spo2", "torque", "pco",
                                      "stance", "oscillation", "rmssd", "sdrr", "stroke", "strokes", "stride", "strides",
                                      "vo2", "effectiveness", "smoothness", "hemoglobin", "work", "rpe", "feel", "zone"};
    static const char* denySubstr[] = {"heart", "respirat", "calorie", "core_temp", "body_temp", "cadence", "hemoglobin"};
    // --strip-hr: heart rate and other body data must still go
    static const char* hrDenyWords[] = {"hr", "hrv", "calories", "stress", "spo2", "rmssd", "sdrr", "vo2", "rpe", "feel",
                                        "zone", "hemoglobin", "stance", "oscillation", "stride", "strides", "stroke", "strokes",
                                        "threshold"};
    static const char* hrDenySubstr[] = {"heart", "respirat", "calorie", "core_temp", "body_temp", "hemoglobin"};
    // --strip-power: power, cadence, pedalling dynamics, weight and what is worked out from them must still go
    static const char* powerDenyWords[] = {"power", "cadence", "watts", "torque", "pco", "balance", "smoothness",
                                           "effectiveness", "work", "cycles", "resistance", "motor", "stand", "phase",
                                           "calories", "threshold", "weight", "tss", "stroke", "strokes"};
    static const char* powerDenySubstr[] = {"power", "cadence", "calorie", "weight", "torque"};
    // whole messages that --strip-power keeps although --strip-health drops them: heart rate data only
    static const std::set<int> powerExtraMesgs = {78}; // hrv: beat to beat intervals
    // the rider's zones (7 zones_target, 216 time_in_zone, v2.8.0): removed whole by --strip-health, kept in part by --strip-hr
    // (power fields) and --strip-power (heart rate fields). Their rows are decided field by field, so the name heuristics
    // below (which cannot tell "threshold heart rate" from a threshold alert) skip them.
    static const std::set<int> partialMesgs = {7, 216};
    std::map<int, std::set<int>> rowsFor;
    std::set<int> decided;
    for (const Row& r : rows) {
        if ((r.dec != "K" && r.dec != "R") || (r.hr != "K" && r.hr != "R") || (r.power != "K" && r.power != "R")) err("bad decision in row " + r.kind + " " + std::to_string(r.mnum) + " " + r.fname);
        if (r.dec == "K" && r.power != "K") err("kept by --strip-health but removed by --strip-power: " + std::to_string(r.mnum) + " " + r.mname + " " + r.fname);
        if (r.kind == "M" && partialMesgs.count(r.mnum) && !(r.dec == "R" && r.hr == "K" && r.power == "K")) err("a partial message is removed by --strip-health and kept by --strip-hr and --strip-power: " + r.mname);
        if (r.kind == "M" && !partialMesgs.count(r.mnum) && r.power != r.dec && !(r.power == "K" && powerExtraMesgs.count(r.mnum))) err("message needs the same decision in --strip-power: " + r.mname);
        if ((r.kind == "F" || r.kind == "M") && r.power == "K" && r.dec != "K" && !partialMesgs.count(r.mnum)) {
            const std::string name = r.kind == "F" ? r.fname : r.mname;
            const std::string w = "_" + name + "_";
            for (const char* d : powerDenyWords) {
                if (w.find(std::string("_") + d + "_") != std::string::npos) err("power KEEP row looks like power data: " + std::to_string(r.mnum) + "." + name + " (word " + d + ")");
            }
            for (const char* d : powerDenySubstr) {
                if (name.find(d) != std::string::npos) err("power KEEP row looks like power data: " + std::to_string(r.mnum) + "." + name + " (" + d + ")");
            }
        }
        if (r.kind == "E" && r.power != r.dec) err("event needs the same decision in --strip-power: " + r.fname);
        if (r.dec == "K" && r.hr != "K") err("kept by --strip-health but removed by --strip-hr: " + std::to_string(r.mnum) + " " + r.mname + " " + r.fname);
        if (r.kind == "M" && !partialMesgs.count(r.mnum) && r.hr != r.dec) err("message needs the same decision in both modes: " + r.mname);
        if (r.kind == "F" && r.hr == "K" && !partialMesgs.count(r.mnum)) {
            const std::string w = "_" + r.fname + "_";
            for (const char* d : hrDenyWords) {
                if (w.find(std::string("_") + d + "_") != std::string::npos) err("hr KEEP field looks like body data: " + std::to_string(r.mnum) + "." + r.fname + " (word " + d + ")");
            }
            for (const char* d : hrDenySubstr) {
                if (r.fname.find(d) != std::string::npos) err("hr KEEP field looks like body data: " + std::to_string(r.mnum) + "." + r.fname + " (" + d + ")");
            }
        }
        if (r.kind == "E" && r.hr == "K") {
            for (const char* d : {"hr_", "heart", "recovery", "calorie"}) {
                if (r.fname.find(d) != std::string::npos) err("hr KEEP event looks like body data: " + r.fname);
            }
        }
        if (r.kind == "M") {
            decided.insert(r.mnum);
            const fit::Profile::MESG* m = fit::Profile::GetMesg(static_cast<FIT_UINT16>(r.mnum));
            if (m == nullptr || m->name != r.mname || m->num != r.mnum) err("message " + std::to_string(r.mnum) + " " + r.mname + " not in profile");
        } else if (r.kind == "F") {
            rowsFor[r.mnum].insert(r.fnum);
            const fit::Profile::FIELD* f = fit::Profile::GetField(static_cast<FIT_UINT16>(r.mnum), static_cast<FIT_UINT8>(r.fnum));
            if (f == nullptr || f->name != r.fname) { err("field " + std::to_string(r.mnum) + "." + std::to_string(r.fnum) + " " + r.fname + " not in profile"); continue; }
            if (r.dec == "K") {
                const std::string w = "_" + r.fname + "_";
                for (const char* d : denyWords) {
                    if (w.find(std::string("_") + d + "_") != std::string::npos) err("KEEP field looks like health data: " + std::to_string(r.mnum) + "." + r.fname + " (word " + d + ")");
                }
                for (const char* d : denySubstr) {
                    if (r.fname.find(d) != std::string::npos) err("KEEP field looks like health data: " + std::to_string(r.mnum) + "." + r.fname + " (" + d + ")");
                }
            }
        } else if (r.kind == "E" && r.dec == "K") {
            for (const char* d : {"hr_", "heart", "cad_", "recovery", "calorie", "power_high", "power_low"}) {
                if (r.fname.find(d) != std::string::npos) err("KEEP event looks like health data: " + r.fname);
            }
        }
    }
    for (int i = 0; i < fit::Profile::MESGS; ++i) {
        const fit::Profile::MESG& m = fit::Profile::mesgs[i];
        if (!decided.count(m.num)) err("profile message " + std::to_string(m.num) + " " + m.name + " has no decision");
        bool kept = false;
        for (const Row& r : rows) if (r.kind == "M" && r.mnum == m.num && (r.dec == "K" || r.hr == "K" || r.power == "K")) kept = true;
        if (!kept) continue;
        for (int j = 0; j < m.numFields; ++j) {
            if (!rowsFor[m.num].count(m.fields[j].num)) err("field " + std::to_string(m.num) + "." + m.fields[j].name + " of a kept message has no row");
        }
    }
    std::cout << rows.size() << " rows checked against profile " << FIT_PROFILE_VERSION_MAJOR << "." << FIT_PROFILE_VERSION_MINOR << ", " << errors << " errors\n";
    return errors == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "rich") == 0) {
        return makeRich(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "gear") == 0) {
        return makeGear(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "zones") == 0) {
        return makeZones(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "zones-rider") == 0) {
        return makeZones(argv[2], false, true);
    }
    if (argc == 3 && std::strcmp(argv[1], "zones-gap") == 0) {
        return makeZones(argv[2], true);
    }
    if (argc == 3 && std::strcmp(argv[1], "dump") == 0) {
        return dump(argv[2]);
    }
    if (argc == 3 && std::strcmp(argv[1], "checktable") == 0) {
        return checkTable(argv[2]);
    }
    std::cerr << "usage: health-fit-tool rich <out.fit> | gear <out.fit> | zones <out.fit> | zones-gap <out.fit> | dump <in.fit> | checktable <tsv>\n";
    return 1;
}
