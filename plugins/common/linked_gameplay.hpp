#pragma once
#include "plugin_status.hpp"
#include <cstdio>
#include <cstring>

namespace soulash_plugins
{
    // The core broadcasts POSTLOAD synchronously after every DLL has registered.
    // Each ready plugin votes once. No file redirects or casts until POSTPOSTLOAD.
    struct LinkedGameplay
    {
        static constexpr unsigned int Ready = 0x53473201;
        static constexpr const char* Members[] = {"Triggers", "Variants", "ExtraEffects", "EffectValues"};
        const SoulashExtenderInterface* api = nullptr;
        bool* active = nullptr;
        unsigned int votes = 0;
        bool finished = false;
        char summary[200]{};

        const char* Missing() const
        {
            for (unsigned int i = 0; i < 4; ++i)
                if (!(votes & (1u << i))) return Members[i];
            return nullptr;
        }

        static void WINAPI Receive(const SoulashExtenderMessage* msg, void* context)
        {
            auto& self = *static_cast<LinkedGameplay*>(context);
            if (self.finished) return;
            if (msg->type == Ready && msg->dataSize == 0)
            {
                for (unsigned int i = 0; i < 4; ++i)
                    if (!std::strcmp(msg->sender, Members[i])) self.votes |= 1u << i;
                return;
            }
            if (std::strcmp(msg->sender, SOULASH_EXTENDER_CORE_SENDER)) return;
            const auto* ext = self.api;
            if (msg->type == SOULASH_EXTENDER_MSG_POSTLOAD)
                ext->dispatchMessage(ext->pluginHandle, Ready, nullptr, 0, nullptr);
            if (msg->type != SOULASH_EXTENDER_MSG_POSTPOSTLOAD) return;
            self.finished = true;
            const char* missing = self.Missing();
            *self.active = missing == nullptr;
            char result[256];
            if (missing)
                _snprintf_s(result, _TRUNCATE, "linked gameplay inactive, waiting for %s. Using log mode.", missing);
            else
                _snprintf_s(result, _TRUNCATE, "linked gameplay active. %s", self.summary);
            ext->log(result);
            ReportStatus(ext, missing ? SOULASH_PLUGIN_STATUS_DEGRADED : SOULASH_PLUGIN_STATUS_ACTIVE, result);
        }

        void Join(const SoulashExtenderInterface* ext, bool& enabled, bool ready, const char* detail)
        {
            api = ext;
            active = &enabled;
            enabled = false;
            strncpy_s(summary, !std::strncmp(detail, "mode=log; ", 10) ? detail + 10 : detail, _TRUNCATE);
            if (ready && ext->registerListener && ext->dispatchMessage &&
                ext->registerListener(ext->pluginHandle, nullptr, Receive, this)) return;
            char reason[256];
            _snprintf_s(reason, _TRUNCATE, "%s cannot join linked gameplay. Check hooks, data and messaging. %s",
                ext->pluginId, summary);
            ext->log(reason);
            ReportStatus(ext, SOULASH_PLUGIN_STATUS_DEGRADED, reason);
        }
    };
}
