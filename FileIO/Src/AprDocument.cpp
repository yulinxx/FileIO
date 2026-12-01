#include "FileIO/AprDocument.h"
#include "AprDocumentData.h"

#include "FileIO/ProcessModelSnapshot.h"

#include "Engine/AprEntity/AprEntity.h"

#include <cstring>
#include <utility>

namespace Fio
{
    AprDocument::AprDocument()
        : m_data(new AprDocumentData())
    {
    }

    AprDocument::~AprDocument()
    {
        delete m_data;
    }

    AprDocument::AprDocument(AprDocument&& other) noexcept
        : m_data(other.m_data)
    {
        other.m_data = nullptr;
    }

    AprDocument& AprDocument::operator=(AprDocument&& other) noexcept
    {
        if (this != &other)
        {
            delete m_data;
            m_data = other.m_data;
            other.m_data = nullptr;
        }

        return *this;
    }

    void AprDocument::clear()
    {
        if (m_data)
        {
            *m_data = AprDocumentData();
        }
        else
        {
            m_data = new AprDocumentData();
        }
    }

    bool AprDocument::isValid() const
    {
        return m_data && (!m_data->entities.empty() || !m_data->borrowedEntities.empty() || !m_data->layers.empty());
    }

    // ---- 元数据 ----

    int32_t AprDocument::metadataVersion() const
    {
        return m_data ? m_data->metadata.version : 0;
    }

    void AprDocument::setMetadataVersion(int32_t version)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.version = version;
    }

    int32_t AprDocument::metadataFileVersion() const
    {
        return m_data ? m_data->metadata.fileVersion : 0;
    }

    void AprDocument::setMetadataFileVersion(int32_t fileVersion)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.fileVersion = fileVersion;
    }

    const char* AprDocument::author() const
    {
        return m_data ? m_data->metadata.author.c_str() : "";
    }

    void AprDocument::setAuthor(const char* author)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.author = author ? author : "";
    }

    const char* AprDocument::softwareName() const
    {
        return m_data ? m_data->metadata.softwareName.c_str() : "";
    }

    void AprDocument::setSoftwareName(const char* name)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.softwareName = name ? name : "";
    }

    const char* AprDocument::softwareVersion() const
    {
        return m_data ? m_data->metadata.softwareVersion.c_str() : "";
    }

    void AprDocument::setSoftwareVersion(const char* version)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.softwareVersion = version ? version : "";
    }

    const char* AprDocument::createdTime() const
    {
        return m_data ? m_data->metadata.createdTime.c_str() : "";
    }

    void AprDocument::setCreatedTime(const char* time)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.createdTime = time ? time : "";
    }

    const char* AprDocument::modifiedTime() const
    {
        return m_data ? m_data->metadata.modifiedTime.c_str() : "";
    }

    void AprDocument::setModifiedTime(const char* time)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.modifiedTime = time ? time : "";
    }

    const char* AprDocument::operatingSystem() const
    {
        return m_data ? m_data->metadata.operatingSystem.c_str() : "";
    }

    void AprDocument::setOperatingSystem(const char* os)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.operatingSystem = os ? os : "";
    }

    const char* AprDocument::description() const
    {
        return m_data ? m_data->metadata.description.c_str() : "";
    }

    void AprDocument::setDescription(const char* desc)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.description = desc ? desc : "";
    }

    // ---- 环境溯源信息 ----

    const char* AprDocument::serialNumber() const
    {
        return m_data ? m_data->metadata.serialNumber.c_str() : "";
    }

    void AprDocument::setSerialNumber(const char* serial)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.serialNumber = serial ? serial : "";
    }

    const char* AprDocument::computerUsername() const
    {
        return m_data ? m_data->metadata.computerUsername.c_str() : "";
    }

    void AprDocument::setComputerUsername(const char* username)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.computerUsername = username ? username : "";
    }

    const char* AprDocument::osVersion() const
    {
        return m_data ? m_data->metadata.osVersion.c_str() : "";
    }

    void AprDocument::setOsVersion(const char* version)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.osVersion = version ? version : "";
    }

    // ---- 图层 ----

    size_t AprDocument::layerCount() const
    {
        return m_data ? m_data->layers.size() : 0;
    }

    void AprDocument::clearLayers()
    {
        if (m_data)
        {
            m_data->layers.clear();
        }
    }

    namespace
    {
        // 名字带 aprAprDocument 前缀：FileIO 也开 unity build，同一 TU 里
        // 多个匿名命名空间的同名辅助函数会互相重定义。
        void aprAprDocumentCopyLayerName(char (&dst)[256], const std::string& src)
        {
            std::strncpy(dst, src.c_str(), sizeof(dst) - 1);
            dst[sizeof(dst) - 1] = '\0';
        }

        void aprAprDocumentCopyProfileName(char (&dst)[128], const std::string& src)
        {
            std::strncpy(dst, src.c_str(), sizeof(dst) - 1);
            dst[sizeof(dst) - 1] = '\0';
        }
    }  // namespace

    bool AprDocument::getLayerAt(size_t index, AprLayerInfo& out) const
    {
        if (!m_data || index >= m_data->layers.size())
        {
            return false;
        }

        const auto& l = m_data->layers[index];
        out.id = l.id;
        aprAprDocumentCopyLayerName(out.name, l.name);
        out.color = l.color;
        out.visible = l.visible;
        out.locked = l.locked;
        out.output = l.output;
        out.defaultProcessId = l.defaultProcessId;
        out.layerType = l.layerType;
        out.fill = l.fill;
        out.fillColor = l.fillColor;
        out.hardwareProfileId = l.hardwareProfileId;
        out.fillHardwareProfileId = l.fillHardwareProfileId;
        return true;
    }

    void AprDocument::addLayer(const AprLayerInfo& layer)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }

        LayerInfo l;
        l.id = layer.id;
        l.name = layer.name;
        l.color = layer.color;
        l.visible = layer.visible;
        l.locked = layer.locked;
        l.layerType = layer.layerType;
        l.fill = layer.fill;
        l.fillColor = layer.fillColor;
        l.output = layer.output;
        l.defaultProcessId = layer.defaultProcessId;
        l.hardwareProfileId = layer.hardwareProfileId;
        l.fillHardwareProfileId = layer.fillHardwareProfileId;
        m_data->layers.push_back(std::move(l));
    }

    size_t AprDocument::hardwareProfileCount() const
    {
        return m_data ? m_data->hardwareProfiles.size() : 0;
    }

    bool AprDocument::getHardwareProfileAt(size_t index, AprHardwareProfileInfo& out) const
    {
        if (!m_data || index >= m_data->hardwareProfiles.size())
        {
            return false;
        }

        const auto& p = m_data->hardwareProfiles[index];
        out.id = p.id;
        aprAprDocumentCopyProfileName(out.name, p.name);
        out.power = p.power;
        out.speed = p.speed;
        out.frequency = p.frequency;
        out.focusOffset = p.focusOffset;
        out.passes = p.passes;
        out.kerfMm = p.kerfMm;
        out.leadInLengthMm = p.leadInLengthMm;
        out.leadInMode = p.leadInMode;
        out.leadInAngleDeg = p.leadInAngleDeg;
        out.contourOrdering = p.contourOrdering;
        return true;
    }

    void AprDocument::addHardwareProfile(const AprHardwareProfileInfo& profile)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }

        HardwareProfileInfo p;
        p.id = profile.id;
        p.name = profile.name;
        p.power = profile.power;
        p.speed = profile.speed;
        p.frequency = profile.frequency;
        p.focusOffset = profile.focusOffset;
        p.passes = profile.passes;
        p.kerfMm = profile.kerfMm;
        p.leadInLengthMm = profile.leadInLengthMm;
        p.leadInMode = profile.leadInMode;
        p.leadInAngleDeg = profile.leadInAngleDeg;
        p.contourOrdering = profile.contourOrdering;
        m_data->hardwareProfiles.push_back(std::move(p));
    }

    void AprDocument::clearHardwareProfiles()
    {
        if (m_data)
        {
            m_data->hardwareProfiles.clear();
        }
    }

    // ---- 工艺 ----

    size_t AprDocument::processCount() const
    {
        return m_data ? m_data->processes.size() : 0;
    }

    bool AprDocument::getProcessAt(size_t index, AprProcessInfo& out) const
    {
        if (!m_data || index >= m_data->processes.size())
        {
            return false;
        }

        const auto& p = m_data->processes[index];
        out.id = p.id;
        std::strncpy(out.name, p.name.c_str(), sizeof(out.name) - 1);
        out.name[sizeof(out.name) - 1] = '\0';
        out.order = p.order;
        out.output = p.output;

        AprProcessParamsInfo& params = out.params;
        params.enabled = p.paramsEnabled;
        params.powerPercent = p.powerPercent;
        params.speedMmPerSec = p.speedMmPerSec;
        params.frequencyHz = p.frequencyHz;
        params.pulseWidthUs = p.pulseWidthUs;
        params.waveformIndex = p.waveformIndex;
        params.passes = p.passes;
        params.fillEnabled = p.fillEnabled;
        params.fillIntervalMm = p.fillIntervalMm;
        params.fillAngleDeg = p.fillAngleDeg;
        params.fillMode = p.fillMode;
        params.kerfMm = p.kerfMm;
        params.rapidSpeedMmPerSec = p.rapidSpeedMmPerSec;
        params.leadInEnabled = p.leadInEnabled;
        params.leadInLengthMm = p.leadInLengthMm;
        params.leadInMode = p.leadInMode;
        params.leadInAngleDeg = p.leadInAngleDeg;
        params.focusOffsetMm = p.focusOffsetMm;
        params.contourOrdering = p.contourOrdering;
        return true;
    }

    void AprDocument::addProcess(const AprProcessInfo& process)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }

        ProcessInfo p;
        p.id = process.id;
        p.name = process.name;
        p.order = process.order;
        p.output = process.output;

        const AprProcessParamsInfo& src = process.params;
        p.paramsEnabled = src.enabled;
        p.powerPercent = src.powerPercent;
        p.speedMmPerSec = src.speedMmPerSec;
        p.frequencyHz = src.frequencyHz;
        p.pulseWidthUs = src.pulseWidthUs;
        p.waveformIndex = src.waveformIndex;
        p.passes = src.passes;
        p.fillEnabled = src.fillEnabled;
        p.fillIntervalMm = src.fillIntervalMm;
        p.fillAngleDeg = src.fillAngleDeg;
        p.fillMode = src.fillMode;
        p.kerfMm = src.kerfMm;
        p.rapidSpeedMmPerSec = src.rapidSpeedMmPerSec;
        p.leadInEnabled = src.leadInEnabled;
        p.leadInLengthMm = src.leadInLengthMm;
        p.leadInMode = src.leadInMode;
        p.leadInAngleDeg = src.leadInAngleDeg;
        p.focusOffsetMm = src.focusOffsetMm;
        p.contourOrdering = src.contourOrdering;

        m_data->processes.push_back(std::move(p));
    }

    bool AprDocument::addProcessTargetLayer(uint32_t processId, uint32_t layerId)
    {
        if (!m_data)
        {
            return false;
        }
        for (auto& p : m_data->processes)
        {
            if (p.id == processId)
            {
                p.targetLayerIds.push_back(layerId);
                return true;
            }
        }
        return false;
    }

    void AprDocument::clearProcesses()
    {
        if (m_data)
        {
            m_data->processes.clear();
        }
    }

    bool AprDocument::getProcessTargetLayers(
        uint32_t processId, uint32_t* outLayerIds, size_t capacity, size_t* outCount) const
    {
        if (!m_data)
        {
            if (outCount)
            {
                *outCount = 0;
            }
            return false;
        }

        for (const auto& p : m_data->processes)
        {
            if (p.id != processId)
            {
                continue;
            }
            const size_t n = p.targetLayerIds.size();
            if (outCount)
            {
                *outCount = n;
            }
            if (outLayerIds && capacity > 0)
            {
                const size_t copy = n < capacity ? n : capacity;
                for (size_t i = 0; i < copy; ++i)
                {
                    outLayerIds[i] = p.targetLayerIds[i];
                }
            }
            return true;
        }

        if (outCount)
        {
            *outCount = 0;
        }
        return false;
    }

    const char* AprDocument::machineProfileRef() const
    {
        return m_data ? m_data->machineProfileRef.c_str() : "";
    }

    void AprDocument::setMachineProfileRef(const char* ref)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->machineProfileRef = ref ? ref : "";
    }

    uint32_t AprDocument::defaultProcessId() const
    {
        return m_data ? m_data->defaultProcessId : 0;
    }

    void AprDocument::setDefaultProcessId(uint32_t processId)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->defaultProcessId = processId;
    }

    int32_t AprDocument::documentUnits() const
    {
        return m_data ? m_data->metadata.units : 0;
    }

    void AprDocument::setDocumentUnits(int32_t units)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->metadata.units = units;
    }

    void AprDocument::setMachiningLayerOrder(const uint32_t* layerIds, size_t count)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->machiningLayerOrder.clear();
        if (layerIds && count > 0)
        {
            m_data->machiningLayerOrder.assign(layerIds, layerIds + count);
        }
    }

    bool AprDocument::getMachiningLayerOrder(uint32_t* outLayerIds, size_t capacity, size_t* outCount) const
    {
        if (!m_data)
        {
            if (outCount)
            {
                *outCount = 0;
            }
            return false;
        }
        const auto& order = m_data->machiningLayerOrder;
        if (outCount)
        {
            *outCount = order.size();
        }
        if (outLayerIds && capacity > 0)
        {
            const size_t copy = order.size() < capacity ? order.size() : capacity;
            for (size_t i = 0; i < copy; ++i)
            {
                outLayerIds[i] = order[i];
            }
        }
        return true;
    }

    // ---- 图元 ----

    size_t AprDocument::entityCount() const
    {
        return m_data ? m_data->entities.size() : 0;
    }

    Eg::AprEntity* AprDocument::entityAt(size_t index) const
    {
        if (!m_data || index >= m_data->entities.size())
        {
            return nullptr;
        }
        return m_data->entities[index].get();
    }

    void AprDocument::addEntity(Eg::AprEntity* entity)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->entities.emplace_back(entity);
    }

    void AprDocument::addBorrowedEntity(const Eg::AprEntity* entity)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }
        m_data->borrowedEntities.push_back(entity);
    }

    void AprDocument::clearEntities()
    {
        if (m_data)
        {
            m_data->entities.clear();
            m_data->borrowedEntities.clear();
        }
    }

    // ---- 群组 ----

    size_t AprDocument::groupCount() const
    {
        return m_data ? m_data->groups.size() : 0;
    }

    bool AprDocument::getGroupAt(size_t index, AprGroupInfo& out) const
    {
        if (!m_data || index >= m_data->groups.size())
        {
            return false;
        }

        const auto& g = m_data->groups[index];
        out.id = g.id;
        std::strncpy(out.name, g.name.c_str(), sizeof(out.name) - 1);
        out.name[sizeof(out.name) - 1] = '\0';
        out.parentGroupId = g.parentGroupId;
        return true;
    }

    void AprDocument::addGroup(uint64_t id, const char* name, uint64_t parentGroupId)
    {
        if (!m_data)
        {
            m_data = new AprDocumentData();
        }

        GroupInfo g;
        g.id = id;
        g.name = name ? name : "";
        g.parentGroupId = parentGroupId;
        m_data->groups.push_back(std::move(g));
    }

    namespace
    {
        Fio::GroupInfo* findGroupInfo(Fio::AprDocumentData* data, uint64_t groupId)
        {
            if (!data)
            {
                return nullptr;
            }
            for (auto& group : data->groups)
            {
                if (group.id == groupId)
                {
                    return &group;
                }
            }
            return nullptr;
        }
    }  // namespace

    bool AprDocument::addGroupMember(uint64_t groupId, uint64_t entityId)
    {
        GroupInfo* group = findGroupInfo(m_data, groupId);
        if (!group)
        {
            return false;
        }
        group->entityIds.push_back(entityId);
        return true;
    }

    bool AprDocument::addGroupSubGroup(uint64_t groupId, uint64_t subGroupId)
    {
        GroupInfo* group = findGroupInfo(m_data, groupId);
        GroupInfo* child = findGroupInfo(m_data, subGroupId);
        if (!group || !child || groupId == subGroupId)
        {
            return false;
        }

        // 成环检查：从 child 向上走，命中 group 即拒绝（写入端已保证正确，这里兜底）。
        for (uint64_t cur = child->parentGroupId; cur != 0;)
        {
            if (cur == groupId)
            {
                return false;
            }
            const GroupInfo* parent = findGroupInfo(m_data, cur);
            if (!parent)
            {
                break;
            }
            cur = parent->parentGroupId;
        }

        group->subGroupIds.push_back(subGroupId);
        return true;
    }

    // ---- 图元-图层/群组映射 ----

    uint32_t AprDocument::entityLayerId(uint64_t entityId) const
    {
        if (!m_data)
        {
            return 0;
        }
        auto it = m_data->entityLayerMap.find(entityId);
        return it != m_data->entityLayerMap.end() ? it->second : 0;
    }

    uint64_t AprDocument::entityGroupId(uint64_t entityId) const
    {
        // 从群组的 entityIds 反向查找
        if (!m_data)
        {
            return 0;
        }
        for (const auto& group : m_data->groups)
        {
            for (uint64_t eid : group.entityIds)
            {
                if (eid == entityId)
                {
                    return group.id;
                }
            }
        }
        return 0;
    }

    void WriteProcessModelToDocument(AprDocument& document, const Eg::ProcessModel& model)
    {
        syDocumentData(document).processModel = std::make_unique<Eg::ProcessModel>(model);
    }

    bool ReadProcessModelFromDocument(const AprDocument& document, Eg::ProcessModel& out)
    {
        const AprDocumentData& data = syDocumentData(document);
        if (!data.processModel)
        {
            return false;
        }
        out = *data.processModel;
        return true;
    }
}  // namespace Fio