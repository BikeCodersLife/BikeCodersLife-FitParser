#include "json_output.h"
#include <iomanip>
#include <sstream>
#include <ctime>
#include <cmath>

namespace {
// JSON has no NaN/Infinity literals; emitting bare -nan (e.g. coasting math on
// a GPX with no power signal) produces invalid JSON that strict parsers reject.
// Coerce any non-finite value to 0.0 so the output always parses.
inline double finite0(double v) { return std::isfinite(v) ? v : 0.0; }
}

std::string JsonOutput::timestampToIso8601(uint32_t timestamp) {
    // FIT epoch: 1989-12-31 00:00:00 UTC
    // Unix epoch: 1970-01-01 00:00:00 UTC
    // Difference: 631065600 seconds
    const uint32_t FIT_EPOCH_OFFSET = 631065600;
    
    time_t unixTime = timestamp + FIT_EPOCH_OFFSET;
    struct tm* timeinfo = gmtime(&unixTime);
    
    std::ostringstream oss;
    oss << std::put_time(timeinfo, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string JsonOutput::escapeJson(const std::string& str) {
    std::ostringstream oss;
    for (char c : str) {
        switch (c) {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b";  break;
            case '\f': oss << "\\f";  break;
            case '\n': oss << "\\n";  break;
            case '\r': oss << "\\r";  break;
            case '\t': oss << "\\t";  break;
            default:   oss << c;      break;
        }
    }
    return oss.str();
}

void JsonOutput::writeCoordinates(const RideStatistic& stats) {
    std::cout << "{" << std::endl;
    std::cout << "  \"coordinates\": [" << std::endl;
    
    const auto& coordinates = stats.coordinates;
    for (size_t i = 0; i < coordinates.size(); ++i) {
        const Coordinate& coord = coordinates[i];
        
        std::cout << "    {";
        std::cout << "\"lat\": " << std::fixed << std::setprecision(6) << coord.lat << ", ";
        std::cout << "\"lon\": " << std::fixed << std::setprecision(6) << coord.lon << ", ";
        std::cout << "\"elevation\": " << std::fixed << std::setprecision(1) << coord.elevation << ", ";
        
        // Speed
        if (coord.hasSpeed) std::cout << "\"speed\": " << std::fixed << std::setprecision(1) << coord.speed << ", ";

        // Health Data
        if (coord.hasHeartRate) std::cout << "\"heartRate\": " << (int)coord.heartRate << ", ";
        if (coord.hasPower) std::cout << "\"power\": " << coord.power << ", ";
        if (coord.hasCadence) std::cout << "\"cadence\": " << (int)coord.cadence << ", ";
        if (coord.hasTemperature) std::cout << "\"temperature\": " << (int)coord.temperature << ", ";
        
        std::cout << "\"timestamp\": \"" << timestampToIso8601(coord.timestamp) << "\"";
        std::cout << "}";
        
        if (i < coordinates.size() - 1) {
            std::cout << ",";
        }
        std::cout << std::endl;
    }
    
    std::cout << "  ]," << std::endl;

    // Per-sensor battery telemetry (battery design 2026-07-26): device_info
    // messages grouped by device_index — identity fields last-seen-wins,
    // samples verbatim. Omitted entirely when the file carries none (Strava
    // exports, Zwift), so existing consumers see byte-identical output.
    if (!stats.deviceInfos.empty()) {
        // Collect distinct device indexes in first-seen order.
        std::vector<uint8_t> indexes;
        for (const auto& rec : stats.deviceInfos) {
            if (!rec.hasDeviceIndex) continue;
            bool seen = false;
            for (uint8_t idx : indexes) if (idx == rec.deviceIndex) { seen = true; break; }
            if (!seen) indexes.push_back(rec.deviceIndex);
        }

        std::cout << "  \"devices\": [" << std::endl;
        for (size_t d = 0; d < indexes.size(); ++d) {
            const uint8_t idx = indexes[d];

            // Identity: last valid value wins (head units repeat identity per
            // burst; later messages are at least as complete as earlier ones).
            DeviceInfoRecord identity;
            identity.deviceIndex = idx;
            for (const auto& rec : stats.deviceInfos) {
                if (!rec.hasDeviceIndex || rec.deviceIndex != idx) continue;
                if (rec.hasManufacturer)     { identity.hasManufacturer = true;     identity.manufacturer = rec.manufacturer; }
                if (rec.hasProduct)          { identity.hasProduct = true;          identity.product = rec.product; }
                if (rec.hasSerialNumber)     { identity.hasSerialNumber = true;     identity.serialNumber = rec.serialNumber; }
                if (rec.hasAntDeviceNumber)  { identity.hasAntDeviceNumber = true;  identity.antDeviceNumber = rec.antDeviceNumber; }
                if (rec.hasAntplusDeviceType){ identity.hasAntplusDeviceType = true;identity.antplusDeviceType = rec.antplusDeviceType; }
                if (rec.hasDeviceType)       { identity.hasDeviceType = true;       identity.deviceType = rec.deviceType; }
                if (rec.hasSourceType)       { identity.hasSourceType = true;       identity.sourceType = rec.sourceType; }
                if (rec.hasSoftwareVersion)  { identity.hasSoftwareVersion = true;  identity.softwareVersion = rec.softwareVersion; }
            }

            std::cout << "    {\"deviceIndex\": " << (int)idx;
            if (identity.hasManufacturer)      std::cout << ", \"manufacturer\": " << identity.manufacturer;
            if (identity.hasProduct)           std::cout << ", \"product\": " << identity.product;
            if (identity.hasSerialNumber)      std::cout << ", \"serialNumber\": " << identity.serialNumber;
            if (identity.hasAntDeviceNumber)   std::cout << ", \"antDeviceNumber\": " << identity.antDeviceNumber;
            if (identity.hasAntplusDeviceType) std::cout << ", \"antplusDeviceType\": " << (int)identity.antplusDeviceType;
            if (identity.hasDeviceType)        std::cout << ", \"deviceType\": " << (int)identity.deviceType;
            if (identity.hasSourceType)        std::cout << ", \"sourceType\": " << (int)identity.sourceType;
            if (identity.hasSoftwareVersion)   std::cout << ", \"softwareVersion\": " << std::fixed << std::setprecision(2) << identity.softwareVersion;

            std::cout << ", \"samples\": [";
            bool firstSample = true;
            for (const auto& rec : stats.deviceInfos) {
                if (!rec.hasDeviceIndex || rec.deviceIndex != idx || !rec.hasTimestamp) continue;
                if (!firstSample) std::cout << ", ";
                firstSample = false;
                std::cout << "{\"t\": \"" << timestampToIso8601(rec.timestamp) << "\"";
                if (rec.hasBatteryVoltage) std::cout << ", \"voltage\": " << std::fixed << std::setprecision(3) << rec.batteryVoltage;
                if (rec.hasBatteryStatus)  std::cout << ", \"status\": " << (int)rec.batteryStatus;
                if (rec.hasBatteryLevel)   std::cout << ", \"level\": " << (int)rec.batteryLevel;
                std::cout << "}";
            }
            std::cout << "]}";
            if (d < indexes.size() - 1) std::cout << ",";
            std::cout << std::endl;
        }
        std::cout << "  ]," << std::endl;
    }

    // Di2 / AXS gear changes (2.7.0): omitted when the file has none, like devices.
    if (!stats.gearEvents.empty()) {
        std::cout << "  \"gearEvents\": [" << std::endl;
        for (size_t g = 0; g < stats.gearEvents.size(); ++g) {
            const auto& ev = stats.gearEvents[g];
            std::cout << "    {\"timestamp\": \"" << timestampToIso8601(ev.timestamp) << "\"";
            if (ev.hasFrontGear)    std::cout << ", \"front\": " << (int)ev.frontGear;
            if (ev.hasRearGear)     std::cout << ", \"rear\": " << (int)ev.rearGear;
            if (ev.hasFrontGearNum) std::cout << ", \"frontNum\": " << (int)ev.frontGearNum;
            if (ev.hasRearGearNum)  std::cout << ", \"rearNum\": " << (int)ev.rearGearNum;
            std::cout << "}";
            if (g + 1 < stats.gearEvents.size()) std::cout << ",";
            std::cout << std::endl;
        }
        std::cout << "  ]," << std::endl;
    }

    // FTP, max / threshold heart rate and zone limits from the file (2.8.0): omitted when the file has none.
    // The boundary arrays are the device's `*_zone_high_boundary` lists, verbatim (bpm / watts).
    if (!stats.zones.empty()) {
        const ZonesRecord& z = stats.zones;
        std::cout << "  \"zones\": {";
        bool first = true;
        auto sep = [&first]() { if (!first) std::cout << ", "; first = false; };
        if (z.hasFtpW)       { sep(); std::cout << "\"ftpW\": " << z.ftpW; }
        if (z.hasMaxHr)      { sep(); std::cout << "\"maxHr\": " << (int)z.maxHr; }
        if (z.hasThresholdHr){ sep(); std::cout << "\"thresholdHr\": " << (int)z.thresholdHr; }
        if (z.hasWeightKg)   { sep(); std::cout << "\"weightKg\": " << std::fixed << std::setprecision(1) << z.weightKg; }
        if (z.hasHeightCm)   { sep(); std::cout << "\"heightCm\": " << z.heightCm; }
        if (z.hasRestingHr)  { sep(); std::cout << "\"restingHr\": " << (int)z.restingHr; }
        if (!z.hrHighBoundaries.empty()) {
            sep();
            std::cout << "\"hrHighBoundaries\": [";
            for (size_t i = 0; i < z.hrHighBoundaries.size(); ++i) std::cout << (i ? ", " : "") << (int)z.hrHighBoundaries[i];
            std::cout << "]";
        }
        if (!z.powerHighBoundaries.empty()) {
            sep();
            std::cout << "\"powerHighBoundaries\": [";
            for (size_t i = 0; i < z.powerHighBoundaries.size(); ++i) std::cout << (i ? ", " : "") << z.powerHighBoundaries[i];
            std::cout << "]";
        }
        std::cout << "}," << std::endl;
    }

    std::cout << "  \"summary\": {" << std::endl;
    std::cout << "    \"points\": " << coordinates.size() << "," << std::endl;
    std::cout << "    \"distanceKm\": " << std::fixed << std::setprecision(2) << stats.distanceKm << "," << std::endl;
    std::cout << "    \"durationMin\": " << std::fixed << std::setprecision(2) << stats.durationMin << "," << std::endl;
    
    // Health Stats
    if (stats.hasHeartRateData) {
        std::cout << "    \"avgHeartRate\": " << std::fixed << std::setprecision(1) << stats.avgHeartRate << "," << std::endl;
        std::cout << "    \"maxHeartRate\": " << std::fixed << std::setprecision(1) << stats.maxHeartRate << "," << std::endl;
    }
    if (stats.hasPowerData) {
        std::cout << "    \"avgPower\": " << std::fixed << std::setprecision(1) << stats.avgPower << "," << std::endl;
        std::cout << "    \"maxPower\": " << std::fixed << std::setprecision(1) << stats.maxPower << "," << std::endl;
        std::cout << "    \"normalizedPower\": " << std::fixed << std::setprecision(1) << stats.normalizedPower << "," << std::endl;
    }
    if (stats.hasCadenceData) {
        std::cout << "    \"avgCadence\": " << std::fixed << std::setprecision(1) << stats.avgCadence << "," << std::endl;
        std::cout << "    \"maxCadence\": " << std::fixed << std::setprecision(1) << stats.maxCadence << "," << std::endl;
    }

    // Speed stats (always output — computed from GPS)
    std::cout << "    \"avgSpeed\": " << std::fixed << std::setprecision(1) << stats.avgSpeed << "," << std::endl;
    std::cout << "    \"maxSpeed\": " << std::fixed << std::setprecision(1) << stats.maxSpeed << "," << std::endl;
    std::cout << "    \"smoothedMaxSpeedKmh\": " << std::fixed << std::setprecision(1) << stats.smoothedMaxSpeed << "," << std::endl;
    std::cout << "    \"movingTimeSec\": " << std::fixed << std::setprecision(0) << stats.movingTimeSec << "," << std::endl;
    // Coasting (moving but not pedalling) — only meaningful when there is a
    // cadence or power signal to detect pedalling.
    if (stats.hasCadenceData || stats.hasPowerData) {
        std::cout << "    \"coastingTimeSec\": " << std::fixed << std::setprecision(0) << finite0(stats.coastingTimeSec) << "," << std::endl;
        std::cout << "    \"coastingDistanceKm\": " << std::fixed << std::setprecision(2) << finite0(stats.coastingDistanceKm) << "," << std::endl;
        std::cout << "    \"coastingPct\": " << std::fixed << std::setprecision(1) << finite0(stats.coastingPct) << "," << std::endl;
    }

    // Roadmap #156: emit FIT session totals when present + valid. PHP
    // prefers these (cycle-computer odometer, barometric ascent, sustained
    // max speed) over Haversine-from-1Hz-GPS recomputation.
    if (stats.hasSessionDistance) {
        std::cout << "    \"sessionDistanceKm\": " << std::fixed << std::setprecision(2) << stats.sessionDistanceKm << "," << std::endl;
    }
    if (stats.hasSessionAscent) {
        std::cout << "    \"sessionElevationGainM\": " << std::fixed << std::setprecision(1) << stats.sessionElevationGainM << "," << std::endl;
    }
    if (stats.hasSessionDescent) {
        std::cout << "    \"sessionElevationLossM\": " << std::fixed << std::setprecision(1) << stats.sessionElevationLossM << "," << std::endl;
    }
    if (stats.hasSessionMaxSpeed) {
        std::cout << "    \"sessionMaxSpeedKmh\": " << std::fixed << std::setprecision(1) << stats.sessionMaxSpeedKmh << "," << std::endl;
    }
    if (stats.hasSessionAvgSpeed) {
        std::cout << "    \"sessionAvgSpeedKmh\": " << std::fixed << std::setprecision(1) << stats.sessionAvgSpeedKmh << "," << std::endl;
    }
    if (stats.hasSessionElapsed) {
        std::cout << "    \"sessionElapsedSec\": " << std::fixed << std::setprecision(0) << stats.sessionElapsedSec << "," << std::endl;
    }
    if (stats.hasSessionMoving) {
        std::cout << "    \"sessionMovingSec\": " << std::fixed << std::setprecision(0) << stats.sessionMovingSec << "," << std::endl;
    }

    // FIT FileId + Session metadata. PHP reads sport / sub_sport /
    // manufacturer / isIndoor to flag trainer rides (MyWhoosh, Zwift,
    // Rouvy, etc.) automatically — without these the activity-log chip
    // has to be flipped by hand on every upload.
    if (stats.hasManufacturer) {
        std::cout << "    \"manufacturer\": " << stats.manufacturer << "," << std::endl;
    }
    if (stats.hasSessionStartTime) {
        std::cout << "    \"sessionStartTime\": \"" << timestampToIso8601(stats.sessionStartTime) << "\"," << std::endl;
    }
    if (stats.hasFileIdSerialNumber) {
        std::cout << "    \"fileIdSerialNumber\": " << stats.fileIdSerialNumber << "," << std::endl;
    }
    if (stats.hasFileIdTimeCreated) {
        std::cout << "    \"fileIdTimeCreated\": \"" << timestampToIso8601(stats.fileIdTimeCreated) << "\"," << std::endl;
    }
    if (stats.hasGarminProduct) {
        std::cout << "    \"garminProduct\": " << stats.garminProduct << "," << std::endl;
    }
    if (stats.hasProductName && !stats.productName.empty()) {
        std::cout << "    \"productName\": \"" << escapeJson(stats.productName) << "\"," << std::endl;
    }
    if (stats.hasSport) {
        std::cout << "    \"sport\": " << static_cast<int>(stats.sport) << "," << std::endl;
    }
    if (stats.hasSubSport) {
        std::cout << "    \"subSport\": " << static_cast<int>(stats.subSport) << "," << std::endl;
    }
    // Always emit isIndoor so PHP can rely on its presence (true or false)
    // and skip the legacy name heuristic when this binary is in use.
    std::cout << "    \"isIndoor\": " << (stats.isIndoor ? "true" : "false") << "," << std::endl;

    std::cout << "    \"startTime\": \"" << timestampToIso8601(stats.startTime) << "\"," << std::endl;
    std::cout << "    \"endTime\": \"" << timestampToIso8601(stats.endTime) << "\"" << std::endl;
    std::cout << "  }" << std::endl;
    std::cout << "}" << std::endl;
}
