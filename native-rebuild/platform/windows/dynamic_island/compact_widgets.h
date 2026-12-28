#pragma once
#include "core/dynamic_island/compact_widgets.h"
#include "core/dynamic_island/island_model.h"
#include "core/performance/performance_metrics.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <optional>
#include <string>

namespace lume::platform::windows {
struct CompactDemand {
    bool power=false,disk=false;
    static constexpr CompactDemand All() noexcept { return {true,true}; }
    constexpr bool operator==(const CompactDemand& other) const noexcept {
        return power==other.power&&disk==other.disk;
    }
};
struct CompactProbes {
    bool (*readPower)(void* context,bool& hasBattery,bool& plugged,bool& charging,
                      std::optional<double>& battery)=nullptr;
    std::optional<double> (*readDisk)(void* context)=nullptr;
    void* context=nullptr;
};
inline constexpr bool CompactWidgetNeedsPower(dynamic_island::CompactWidget widget) noexcept {
    return widget==dynamic_island::CompactWidget::Power||widget==dynamic_island::CompactWidget::Battery;
}
inline constexpr bool CompactWidgetNeedsDisk(dynamic_island::CompactWidget widget) noexcept {
    return widget==dynamic_island::CompactWidget::Disk;
}
inline constexpr CompactDemand CompactDemandFor(dynamic_island::CompactWidget left,
    dynamic_island::CompactWidget right,bool expanded,bool expandedSystem) noexcept {
    if(expanded)return {expandedSystem,false};
    return {CompactWidgetNeedsPower(left)||CompactWidgetNeedsPower(right),
            CompactWidgetNeedsDisk(left)||CompactWidgetNeedsDisk(right)};
}
bool CompactDiskChanged(const std::optional<double>& before,const std::optional<double>& after) noexcept;
struct CompactData {
    SYSTEMTIME time{};
    std::optional<double> battery,disk;
    bool plugged=false,hasBattery=false,charging=false;
    unsigned files=0;
    ULONGLONG refreshed=0,powerAt=0,diskAt=0;
    bool powerSampled=false,diskSampled=false;
    void Prune(CompactDemand keep) noexcept;
    void Refresh(CompactDemand demand=CompactDemand::All(),std::optional<ULONGLONG> nowOverride={},
                 const CompactProbes* probes=nullptr);
};
struct CompactValue {
    std::wstring text=L"—",secondary;
    std::optional<double> progress,secondProgress;
    std::uint32_t color=0x8abfff;
    bool available=false;
};
CompactValue ReadCompact(dynamic_island::CompactWidget,const CompactData&,const dynamic_island::Weather&,
    const std::optional<performance::Snapshot>&,bool english=false);
void DrawCompact(WidgetCanvas&,dynamic_island::CompactWidget,WidgetRect,const CompactData&,
    const dynamic_island::Weather&,const std::optional<performance::Snapshot>&,bool english,float alpha,bool right=false);
}
