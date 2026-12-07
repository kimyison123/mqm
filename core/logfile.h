// logfile.h - 기록 파일(.mqmlog) 저장과 불러오기
#pragma once

#include "util.h"
#include "symbols.h"
#include "../shared/mqm_shared.h"

namespace mqm {

struct LogData {
    int64_t  qpcFreq;
    uint64_t baseQpc;
    uint64_t baseWall;  // baseQpc 시점의 FILETIME (UTC)
    uint32_t pid, tid, bits;
    uint32_t thrWaitMs;
    double   thrDurMs;
    uint32_t queueLimit;  // 기록한 PC의 큐 한도 (0 = 파일에 없음)
    std::wstring exe;
    std::vector<MqmRecord> recs;
    std::vector<ModuleInfo> modules;
    std::vector<std::pair<uint64_t, std::wstring> > symbols;  // 호출 주소 -> 표시 문자열
    std::vector<std::pair<uint32_t, std::wstring> > names;    // 메시지 ID -> 이름
    SourceList sources;                                       // 호출 주소 -> 소스 위치

    LogData() : qpcFreq(1), baseQpc(0), baseWall(0), pid(0), tid(0), bits(0), thrWaitMs(0), thrDurMs(0), queueLimit(0) {}
};

bool SaveLog(const std::wstring& path, const LogData& d, std::wstring& err);
bool LoadLog(const std::wstring& path, LogData& d, std::wstring& err);

}  // namespace mqm
