// `native-tests.exe --layouts <game exe>`: the update check. Maps a game
// executable into this process without running it (DONT_RESOLVE_DLL_REFERENCES:
// relocated, unwind data registered, no imports, no entry point), finds every
// anchor the plugins look up at start (src/image_anchors.hpp, the same code
// the extender's services use), and runs each plugin's layout locator on it.
// One line per check; exit code 0 when every plugin would work, 1 otherwise.
// Run it after a game update, before starting the game (scripts\CheckGameUpdate.cmd).
//
// Not covered (runtime only): TestBot's screen classes, Variants' KERNEL32
// import hooks, and the component offsets read live by game_state.hpp.

namespace layout_oracle
{
    const unsigned char* g_image = nullptr;
    std::size_t g_imageSize = 0;
    int g_problems = 0;

    std::uintptr_t Rva(const void* address)
    {
        const auto* p = static_cast<const unsigned char*>(address);
        return p == nullptr || p < g_image ? 0 : static_cast<std::uintptr_t>(p - g_image);
    }

    const unsigned char* FirstFunctionReferencing(const char* text, unsigned* countOut = nullptr)
    {
        static std::uintptr_t functions[soulash::image_anchors::MaximumFunctionHits];
        unsigned count = 0;
        if (!soulash::image_anchors::FunctionsReferencingString(g_image, text, std::strlen(text), functions, count))
        {
            count = 0;
        }
        if (countOut != nullptr) *countOut = count;
        return count == 0 ? nullptr : reinterpret_cast<const unsigned char*>(functions[0]);
    }

    void* Vtable(const char* name)
    {
        void* vtable = nullptr;
        if (!soulash::image_anchors::RttiVtable(g_image, name, vtable)) return nullptr;
        return vtable;
    }

    const unsigned char* Method(const char* rttiName, unsigned slot)
    {
        void* vtable = Vtable(rttiName);
        if (vtable == nullptr) return nullptr;
        return soulash_plugins::OriginalCodePointer(g_image, g_imageSize, static_cast<void* const*>(vtable) + slot);
    }

    void Report(const char* plugin, bool ok, const char* detail, bool required = true)
    {
        if (!ok && required) ++g_problems;
        std::cout << (ok ? "OK    " : required ? "FAIL  " : "WARN  ") << plugin << ": " << detail << "\n";
    }

    void Anchor(const char* text)
    {
        unsigned count = 0;
        const unsigned char* first = FirstFunctionReferencing(text, &count);
        char line[320];
        if (first == nullptr)
            sprintf_s(line, "string \"%s\" is referenced by no function", text);
        else
            sprintf_s(line, "string \"%s\" -> 0x%llX%s", text, static_cast<unsigned long long>(Rva(first)),
                count > 1 ? " (several functions; plugins use the first)" : "");
        Report("anchor", first != nullptr, line);
    }

    void Rtti(const char* name)
    {
        void* vtable = Vtable(name);
        char line[320];
        sprintf_s(line, "RTTI %s -> vtable 0x%llX", name, static_cast<unsigned long long>(Rva(vtable)));
        Report("anchor", vtable != nullptr, vtable != nullptr ? line : (sprintf_s(line, "RTTI %s not found", name), line));
    }

    template <typename Fn>
    auto Guarded(Fn fn, decltype(fn()) onFault) -> decltype(fn())
    {
        __try
        {
            return fn();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return onFault;
        }
    }

    soulash_plugins::AbilityBarLayout AbilityBar()
    {
        soulash_plugins::AbilityBarLayout layout;
        void* vtable = Vtable("DrawActionBar");
        if (vtable == nullptr)
        {
            layout.failure = "DrawActionBar vtable not found";
            return layout;
        }
        void* const* slots = static_cast<void* const*>(vtable);
        return soulash_plugins::VerifyAbilityBarLayout(g_image, g_imageSize,
            soulash_plugins::OriginalCodePointer(g_image, g_imageSize, slots + 1),
            soulash_plugins::OriginalCodePointer(g_image, g_imageSize, slots + 4));
    }

    soulash_plugins::SaveNameLocation SaveName()
    {
        static std::uintptr_t savers[soulash::image_anchors::MaximumFunctionHits];
        unsigned count = 0;
        soulash_plugins::SaveNameLocation location;
        location.failure = "no function references \"Saving player\"";
        if (!soulash::image_anchors::FunctionsReferencingString(g_image, "Saving player", 13, savers, count)) return location;
        for (unsigned i = 0; i < count && i < 4; ++i)
        {
            location = soulash_plugins::LocateSaveName(g_image, g_imageSize, reinterpret_cast<const unsigned char*>(savers[i]));
            if (location.found) break;
        }
        return location;
    }
}

int RunLayoutOracle(const wchar_t* exePath)
{
    using namespace layout_oracle;
    HMODULE mapped = LoadLibraryExW(exePath, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (mapped == nullptr)
    {
        std::cout << "FAIL: cannot map the executable (error " << GetLastError() << ")\n";
        return 1;
    }
    g_image = reinterpret_cast<const unsigned char*>(mapped);
    g_imageSize = soulash_plugins::MappedImageSize(g_image);
    {
        char line[64];
        sprintf_s(line, "image size 0x%zX", g_imageSize);
        std::cout << "Mapped ";
        std::wcout << exePath;
        std::cout << " (" << line << ", nothing executed)\n";
    }
    char line[512];

    // ---- anchors every plugin starts from --------------------------------
    std::cout << "-- anchors\n";
    Anchor("UseAbility: Entity {} is casting {}. Applying effects.");
    Anchor("EntityAttack: Attacked entity {}");
    Anchor("Queued Ability");
    Anchor("killing an ally");
    Anchor("EntityAttack: Attack performed.");
    Anchor("core_2_Parry");
    Anchor("BaseAttack {}: Deleted entity {}");
    Anchor("*** Loading amplifiers from mod {}.");
    Anchor("Saving player");
    Rtti("DrawActionBar");
    Rtti(".?AUAbilityUser@@");
    Rtti(".?AVProgressEffects@@");
    Rtti(".?AVThrow@@");
    const char* const storages[] = {"AbilityUser", "Effects", "Equipment", "Health", "Item", "Name", "Party", "Player",
        "Skills", "Stackable", "Stamina", "Tags", "Weapon", "Actor", "Position2D"};
    for (const char* storage : storages)
    {
        char storageName[160], componentName[160];
        sprintf_s(storageName, ".?AV?$ECStorage@U%s@@@ASEngine@@", storage);
        sprintf_s(componentName, ".?AU%s@@", storage);
        const bool found = Vtable(storageName) != nullptr && Vtable(componentName) != nullptr;
        sprintf_s(line, "component storage %s %s", storage, found ? "found" : "NOT found (Triggers conditions lose it)");
        Report("anchor", found, line, false);
    }

    // ---- per plugin -------------------------------------------------------
    std::cout << "-- plugins\n";
    soulash_plugins::AbilityBarLayout failedBar;
    failedBar.failure = "access fault while reading game code";
    const auto bar = Guarded([] { return AbilityBar(); }, failedBar);
    sprintf_s(line, "ability-bar layout %s (player id global 0x%llX, bar rect %s)%s%s",
        bar.verified ? "verified" : "NOT verified", static_cast<unsigned long long>(bar.playerEntityIdRva),
        bar.barRectVerified ? "ok" : "unverified", bar.verified ? "" : ": ", bar.verified ? "" : bar.failure);
    Report("AbilityBarProbe, AbilityBarWheel, TestBot", bar.verified, line);

    soulash_plugins::SaveNameLocation failedSave;
    failedSave.failure = "access fault while reading game code";
    const auto save = Guarded([] { return SaveName(); }, failedSave);
    sprintf_s(line, "save-name string %s (singleton 0x%llX + 0x%X)%s%s", save.found ? "found" : "NOT found",
        static_cast<unsigned long long>(save.singletonRva), save.nameOffset, save.found ? "" : ": ",
        save.found ? "" : save.failure);
    Report("AbilityBarProbe", save.found, line, false);

    soulash_plugins::TriggerAnchors anchors;
    anchors.useAbilityUpdate = FirstFunctionReferencing("UseAbility: Entity {} is casting {}. Applying effects.");
    anchors.entityAttack = FirstFunctionReferencing("EntityAttack: Attacked entity {}");
    anchors.queuedAbility = FirstFunctionReferencing("Queued Ability");
    anchors.onDeathUpdate = FirstFunctionReferencing("killing an ally");
    anchors.entityAttackUpdate = FirstFunctionReferencing("EntityAttack: Attack performed.");
    anchors.parryExperience = FirstFunctionReferencing("core_2_Parry");
    anchors.progressEffectsUpdate = Method(".?AVProgressEffects@@", 1);
    soulash_plugins::TriggerLayout failedTrigger;
    failedTrigger.failure = "access fault while reading game code";
    const auto trigger = Guarded([&anchors] {
        return soulash_plugins::LocateTriggerLayout(g_image, g_imageSize, anchors); }, failedTrigger);
    sprintf_s(line, "trigger layout %s: on-cast 0x%llX, on-attack 0x%llX, kill 0x%llX, turn 0x%llX, damage 0x%llX, "
        "parry 0x%llX, attack-end 0x%llX, deflect 0x%llX, clock 0x%llX, registry 0x%llX%s%s",
        trigger.verified ? "verified" : "NOT verified",
        static_cast<unsigned long long>(Rva(trigger.onCastTrigger)), static_cast<unsigned long long>(Rva(trigger.onAttackTrigger)),
        static_cast<unsigned long long>(Rva(trigger.onKillTrigger)), static_cast<unsigned long long>(Rva(trigger.onTurnTick)),
        static_cast<unsigned long long>(Rva(trigger.onDamageDealt)), static_cast<unsigned long long>(Rva(trigger.onParry)),
        static_cast<unsigned long long>(Rva(trigger.onAttackEnd)), static_cast<unsigned long long>(Rva(trigger.onDeflect)),
        static_cast<unsigned long long>(Rva(trigger.gameClock)), static_cast<unsigned long long>(Rva(trigger.abilityRegistry)),
        trigger.verified ? "" : ": ", trigger.verified ? "" : trigger.failure);
    Report("Triggers", trigger.verified, line);
    const bool allEvents = trigger.onKillTrigger && trigger.onTurnTick && trigger.onDamageDealt && trigger.onParry
        && trigger.onAttackEnd && trigger.onDeflect && trigger.gameClock;
    Report("Triggers", allEvents, allEvents ? "every event routine located"
        : "some event routines not located (their rules will not fire; see the RVAs above, 0x0 = missing)", false);

    const unsigned char* throwUpdate = Method(".?AVThrow@@", 1);
    const unsigned char* baseAttack = FirstFunctionReferencing("BaseAttack {}: Deleted entity {}");
    soulash_plugins::ThrowLayout failedThrow;
    failedThrow.failure = "access fault while reading game code";
    const auto throws = Guarded([throwUpdate, baseAttack] {
        return soulash_plugins::LocateThrowLayout(g_image, g_imageSize, throwUpdate, baseAttack); }, failedThrow);
    sprintf_s(line, "throw layout %s%s%s", throws.verified ? "verified" : "NOT verified", throws.verified ? "" : ": ",
        throws.verified ? "" : throws.failure);
    Report("Triggers (throws.json)", throws.verified, line);
    Report("Runic Magic", throws.worldMap && throws.removeFromTile && throws.destroyEntity,
        throws.destroyEntity ? "rune consumption located" : throws.consumeFailure);

    const unsigned char* amplifierLoader = FirstFunctionReferencing("*** Loading amplifiers from mod {}.");
    soulash_plugins::ExtraEffectsLayout failedExtra;
    failedExtra.failure = "access fault while reading game code";
    const auto extra = Guarded([&anchors, amplifierLoader] {
        return soulash_plugins::LocateExtraEffectsLayout(g_image, g_imageSize, amplifierLoader, anchors.useAbilityUpdate); },
        failedExtra);
    sprintf_s(line, "parsers %s, dispatcher %s, stacks %s%s%s", extra.parsersVerified ? "verified" : "NOT verified",
        extra.dispatchVerified ? "verified" : "NOT verified", extra.stacksVerified ? "verified" : "NOT verified",
        extra.failure[0] == '\0' ? "" : "; note: ", extra.failure);
    Report("ExtraEffects (stack casts)", extra.damageStacksReturn != nullptr, "turn damage to stacks");
    Report("ExtraEffects (summons)", extra.createSummon && extra.magicPower, "summon creation and Magic Power");
    Report("ExtraEffects", extra.parsersVerified && extra.dispatchVerified && extra.stacksVerified, line);

    soulash_plugins::PassiveCollectorLayout failedPassive;
    failedPassive.failure = "access fault while reading game code";
    const auto passive = Guarded([] {
        return soulash_plugins::LocatePassiveCollectorLayout(g_image, g_imageSize); }, failedPassive);
    sprintf_s(line, "passive collector %s%s%s", passive.verified ? "verified" : "NOT verified",
        passive.verified ? "" : ": ", passive.verified ? "" : passive.failure);
    Report("AbilityPassives", passive.verified, line);

    soulash_plugins::EffectValuesLayout failedValues;
    failedValues.failure = "access fault while reading game code";
    const auto values = Guarded([] {
        return soulash_plugins::LocateEffectValuesLayout(g_image, g_imageSize); }, failedValues);
    sprintf_s(line, "value readers %s (secondary 0x%llX, third 0x%llX)%s%s", values.verified ? "verified" : "NOT verified",
        static_cast<unsigned long long>(Rva(values.secondary)), static_cast<unsigned long long>(Rva(values.third)),
        values.verified ? "" : ": ", values.verified ? "" : values.failure);
    Report("EffectValues", values.verified, line);

    soulash_plugins::MagicScalingLayout failedMagic;
    failedMagic.failure = "access fault while reading game code";
    const auto magic = Guarded([&anchors] {
        return soulash_plugins::LocateMagicScalingLayout(g_image, g_imageSize, anchors.useAbilityUpdate); }, failedMagic);
    sprintf_s(line, "stat getters %s, bleed %s, knockback %s%s%s", magic.verified ? "verified" : "NOT verified",
        magic.bleedRoutine != nullptr ? "found" : "NOT found", magic.knockbackRoutine != nullptr ? "found" : "NOT found",
        magic.verified ? "" : ": ", magic.verified ? "" : magic.failure);
    Report("MagicScaling", magic.verified && magic.bleedRoutine != nullptr && magic.knockbackRoutine != nullptr, line);

    std::cout << (g_problems == 0 ? "RESULT: every plugin's game code was found and verified on this build.\n"
                                  : "RESULT: ")
              << (g_problems == 0 ? "" : std::to_string(g_problems) + " required check(s) FAILED; those plugins will go inactive on this build.\n");
    FreeLibrary(mapped);
    return g_problems == 0 ? 0 : 1;
}
