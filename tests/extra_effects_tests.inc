// Included inside the anonymous namespace of tests.cpp (uses Check/failures).
// Tests for the ExtraEffects plugin's pure parts: code location
// (plugins/common/extra_effects_layout.hpp) and the rules
// (plugins/common/extra_effects_rules.hpp).

struct ExtraImage
{
    static constexpr std::size_t Size = 0x3000;
    static constexpr std::size_t AbilityConverter = 0x100;
    static constexpr std::size_t AmplifierLoader = 0x400;
    static constexpr std::size_t UseAbility = 0x1000;
    static constexpr std::size_t ParseValue = 0x2000;
    static constexpr std::size_t ParseSecondary = 0x2200;
    static constexpr std::size_t Dispatcher = 0x2400;
    static constexpr std::size_t Other = 0x2600;
    static constexpr std::size_t Decoy = 0x2700;
    static constexpr std::size_t StackerRoutine = 0x2800;
    static constexpr std::size_t ApplyStacks = 0x2A00;
    static constexpr std::size_t SummonRoutine = 0x2B00;
    static constexpr std::size_t CreateSummon = 0x2B80;
    static constexpr std::size_t DamageRoutine = 0x2C00;
    static constexpr std::size_t MagicPower = 0x2C80;
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(Size, 0xCC);
    std::size_t dispatchCallEnd = 0;
    std::size_t stackCallEnd = 0;
    std::size_t summonCallEnd = 0;
    std::size_t damageCallEnd = 0;

    std::size_t Put(std::size_t at, std::initializer_list<std::uint8_t> code)
    {
        std::copy(code.begin(), code.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at));
        return at + code.size();
    }

    std::size_t Rel(std::size_t at, std::size_t target)
    {
        const auto value = static_cast<std::int32_t>(
            static_cast<std::int64_t>(target) - static_cast<std::int64_t>(at + 4));
        std::memcpy(bytes.data() + at, &value, sizeof(value));
        return at + 4;
    }

    explicit ExtraImage(std::size_t abilityParse = ParseValue, bool stackerCalled = true)
    {
        // decoys: the same shapes calling something else, found first (as in the real exe)
        std::size_t at = Put(0x10, {0x4C, 0x8D, 0x43, 0x40, 0x48, 0x8D, 0x53, 0x20, 0x48, 0x8D, 0x4D, 0xB7, 0xE8});
        Rel(at, Dispatcher);
        at = Put(AmplifierLoader + 0x10, {0x4C, 0x8B, 0xC3, 0x48, 0x8D, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0x8D,
            0x8C, 0x24, 0x00, 0x01, 0x00, 0x00, 0xE8});
        Rel(at, Decoy);
        at = Put(AbilityConverter + 0x34, {0x4C, 0x8D, 0x43, 0x40, 0x48, 0x8D, 0x53, 0x20, 0x48, 0x8D, 0x4D,
            0xDF, 0xE8});
        Rel(at, abilityParse);
        at = Put(AmplifierLoader + 0x80, {0x4C, 0x8B, 0xC3, 0x48, 0x8D, 0x94, 0x24, 0xF0, 0x00, 0x00, 0x00, 0x48, 0x8D,
            0x8C, 0x24, 0xF0, 0x01, 0x00, 0x00, 0xE8});
        Rel(at, ParseValue);
        at = Put(AmplifierLoader + 0x300, {0x4C, 0x8B, 0xC3, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x8C, 0x24, 0x38, 0x01, 0x00,
            0x00, 0xE8});
        Rel(at, ParseSecondary);
        at = Put(UseAbility + 0x40, {0x45, 0x8B, 0x09, 0x4D, 0x8B, 0xC5, 0x41, 0x8B, 0xD6, 0x4C, 0x8B, 0x64, 0x24, 0x50,
            0x49, 0x8B, 0x4C, 0x24, 0x08, 0xE8});
        dispatchCallEnd = Rel(at, Dispatcher);
        Put(ParseSecondary + 0x72, {0xC7, 0x07, 0x41, 0x00, 0x00, 0x00});
        for (std::size_t function : {ParseValue, Dispatcher, Other, Decoy}) Put(function, {0x48, 0x89, 0x5C, 0x24, 0x08, 0xC3});
        // the dispatcher's stacker routine and its apply-stacks call
        if (stackerCalled) Rel(Put(Dispatcher + 0x20, {0xE8}), StackerRoutine);
        at = Put(StackerRoutine + 0x60, {0x89, 0x7C, 0x24, 0x28, 0xF3, 0x0F, 0x11, 0x74, 0x24, 0x20, 0x45, 0x8B, 0xCE, 0x45,
            0x8B, 0xC4, 0x48, 0x8B, 0xD6, 0x49, 0x8B, 0xCD, 0xE8});
        stackCallEnd = Rel(at, ApplyStacks);
        Put(ApplyStacks, {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57});
        // the summon routine's CreateSummon call, the damage routine's apply-stacks
        // call (turn_damage_to_stacks) and the Magic Power getter
        at = Put(SummonRoutine, {0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x20, 0x41, 0x0F, 0x28, 0xD8, 0x44, 0x8B, 0x44, 0x24, 0x30,
            0x48, 0x8D, 0x95, 0xC8, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xCB, 0xE8});
        summonCallEnd = Rel(at, CreateSummon);
        Put(CreateSummon, {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
            0x41, 0x57});
        at = Put(DamageRoutine, {0x89, 0x44, 0x24, 0x28, 0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x20, 0x45, 0x8B, 0x4D, 0x00, 0x45,
            0x8B, 0xC7, 0x48, 0x8D, 0x95, 0x30, 0x05, 0x00, 0x00, 0x49, 0x8B, 0xCC, 0xE8});
        damageCallEnd = Rel(at, ApplyStacks);
        Put(MagicPower, {0x40, 0x53, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC});
        at = Put(MagicPower + 0x20, {0x44, 0x8B, 0xFA, 0x4C, 0x8B, 0xF1, 0xE8});
        at = Rel(at, MagicPower);   // (not before the stacker routine: the dispatcher scan would count it)
        Put(at, {0x99, 0x41, 0xB8, 0x1E, 0x00, 0x00, 0x00, 0x2B, 0xC2, 0x49, 0x8B, 0xCE, 0xD1, 0xF8});
    }
};

void TestExtraEffectsLayout()
{
    using namespace soulash_plugins;
    {
        // 0.10.7 (48b8f5cf): the 4th argument is loaded as mov r9d,[rdi+1A0h] instead of mov r9d,[r9].
        ExtraImage image;
        image.Put(ExtraImage::UseAbility + 0x3C, {0x44, 0x8B, 0x8F, 0xA0, 0x01, 0x00, 0x00});
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(layout.dispatchVerified && layout.dispatcher == base + ExtraImage::Dispatcher
                && layout.castReturn == base + image.dispatchCallEnd,
            "extra effects layout: 0.10.7 dispatcher call (mov r9d,[rdi+disp32]) is found");
        image.Put(ExtraImage::UseAbility + 0x3C, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90});
        const ExtraEffectsLayout unknown = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(!unknown.dispatchVerified, "extra effects layout: refuses a dispatcher call with an unknown 4th-argument load");
    }
    {
        ExtraImage image;
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(layout.parsersVerified && layout.dispatchVerified, "extra effects layout: both halves verified");
        Check(layout.parseValue == base + ExtraImage::ParseValue, "extra effects layout: value parser");
        Check(layout.parseSecondary == base + ExtraImage::ParseSecondary, "extra effects layout: secondary parser");
        Check(layout.dispatcher == base + ExtraImage::Dispatcher, "extra effects layout: dispatcher");
        Check(layout.castReturn == base + image.dispatchCallEnd, "extra effects layout: cast return address");
        Check(layout.failure[0] == '\0', "extra effects layout: no failure text");
        Check(layout.stacksVerified && layout.applyStacks == base + ExtraImage::ApplyStacks
                && layout.stackerApplyReturn == base + image.stackCallEnd,
            "extra effects layout: apply-stacks primitive and its stacker-routine return address");
        Check(layout.createSummon == base + ExtraImage::CreateSummon && layout.summonReturn == base + image.summonCallEnd,
            "extra effects layout: summon creation and its return address");
        Check(layout.damageStacksReturn == base + image.damageCallEnd,
            "extra effects layout: turn_damage_to_stacks apply-stacks return address");
        Check(layout.magicPower == base + ExtraImage::MagicPower, "extra effects layout: Magic Power getter");
    }
    {
        ExtraImage image;
        const auto* base = image.bytes.data();
        auto locate = [&]() {
            return LocateExtraEffectsLayout(base, image.bytes.size(), base + ExtraImage::AmplifierLoader,
                base + ExtraImage::UseAbility).damageStacksReturn;
        };
        image.Put(ExtraImage::DamageRoutine + 14, {0x44, 0x8B, 0xC6});
        Check(locate() == base + image.damageCallEnd, "Shatterfrost: 0.10.7.1 caster register");
        image.Put(ExtraImage::DamageRoutine + 16, {0xC7});
        Check(!locate(), "Shatterfrost: unknown caster register refused");
        image.Put(ExtraImage::DamageRoutine + 16, {0xC6});
        image.Rel(image.damageCallEnd - 4, ExtraImage::Other);
        Check(!locate(), "Shatterfrost: unrelated call refused");
    }
    {
        ExtraImage image;
        image.Put(ExtraImage::CreateSummon, {0x90});   // wrong prologue
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(layout.createSummon == nullptr && layout.summonReturn == nullptr && layout.magicPower == nullptr
                && layout.stacksVerified,
            "extra effects layout: summon creation refused without its prologue (the rest still found)");
    }
    {
        ExtraImage image(ExtraImage::ParseValue, false);
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(layout.dispatchVerified && !layout.stacksVerified && layout.applyStacks == nullptr,
            "extra effects layout: apply-stacks refused when the dispatcher does not call its routine");
        Check(layout.damageStacksReturn == nullptr, "extra effects layout: no turn_damage_to_stacks hook without apply-stacks");
    }
    {
        ExtraImage image(ExtraImage::Other);
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, base + ExtraImage::UseAbility);
        Check(!layout.parsersVerified && layout.parseValue == nullptr, "extra effects layout: parsers refused when the call sites disagree");
        Check(layout.dispatchVerified, "extra effects layout: dispatcher still found on its own");
    }
    {
        ExtraImage image;
        const auto* base = image.bytes.data();
        const ExtraEffectsLayout layout = LocateExtraEffectsLayout(base, image.bytes.size(),
            base + ExtraImage::AmplifierLoader, nullptr);
        Check(layout.parsersVerified && !layout.dispatchVerified, "extra effects layout: no UseAbility anchor");
    }
}

void TestExtraEffectsRules()
{
    namespace xe = soulash_plugins::extra_effects;
    {
        xe::Parsed cleanse;
        std::string error;
        Check(xe::ParseAbility(R"({"id":"ward","target":"self","effects":{"clear_self_stackers":["acid_corrosion"]}})",
                  cleanse, error) && !cleanse.chances.Empty()
            && cleanse.chances.clearSelfStackers == std::vector<std::string>{"acid_corrosion"},
            "cleanse keeps the named stacker id");
        Check(xe::ParseAbility(R"({"id":"ward","target":"aoe_tile","effects":{"clear_self_stackers":["acid_corrosion"]}})",
                  cleanse, error) && cleanse.chances.Empty() && !cleanse.notes.empty(),
            "a cleanse refuses an ambiguous non-self cast");
        Check(xe::ParseAbility(R"({"id":"wave","effects":{"stacker_count":1,"clear_timed_on_stacker":["88","89"]},"effects_keys":{"stacker":"soak"}})",
                  cleanse, error) && !cleanse.chances.Empty()
            && cleanse.chances.timedCleanseStacker == "soak"
            && cleanse.chances.clearTimedAbilities == std::vector<std::string>{"88", "89"},
            "timed cleanse binds to the native stacker");
        Check(xe::ParseAbility(R"({"id":"wave","effects":{"clear_timed_on_stacker":["88"]}})",
                  cleanse, error) && cleanse.chances.Empty() && !cleanse.notes.empty(),
            "timed cleanse requires a native stacker");
        Check(xe::ParseAbility(R"({"id":"revert","target":"self","effects":{"end_self_transformation":true,"clear_self_stackers":["wolf"]}})",
                  cleanse, error) && !cleanse.chances.Empty() && cleanse.chances.endSelfTransformation
            && cleanse.chances.clearSelfStackers == std::vector<std::string>{"wolf"},
            "reversion can be combined with clearing named form stacks");
        Check(xe::ParseAbility(R"({"id":"revert","target":"actor","effects":{"end_self_transformation":true}})",
                  cleanse, error) && cleanse.chances.Empty() && !cleanse.notes.empty(),
            "reversion requires a self ability");
    }
    Check(xe::AliasFor("critical_hit").kind == xe::AliasKind::Rename
        && std::string(xe::AliasFor("critical_hit").target) == "critical_hit_chance", "extra effects: critical_hit alias");
    Check(xe::AliasFor("slow").kind == xe::AliasKind::Rename && std::string(xe::AliasFor("slow").target) == "movement_speed",
        "extra effects: slow alias (positive movement_speed is slower)");
    Check(xe::AliasFor("target_resistance").kind == xe::AliasKind::SwapWithSecondary, "extra effects: target_resistance alias");
    Check(xe::AliasFor("critical_hit_chance").kind == xe::AliasKind::None && xe::AliasFor(nullptr).kind == xe::AliasKind::None,
        "extra effects: real keys are left alone");

    Check(xe::CastOnHitTarget("cast_ability_on_hit:core_2_overload") == "core_2_overload", "extra effects: cast target");
    Check(xe::CastOnHitTarget("cast_ability_on_hit:").empty() && xe::CastOnHitTarget("core_2_overload").empty(),
        "extra effects: malformed cast target");

    std::string error;
    xe::Parsed ability;
    Check(xe::ParseAbility(R"({"id": "nova", "effects": {"damage": [1, 2], "repeat_chance": 0.05,
        "apply_chance": {"value": "cast_ability_on_hit:spark", "secondary_value": 0.25}}})", ability, error),
        "extra effects: ability parses");
    Check(ability.id == "nova" && ability.chances.repeat == 0.05 && ability.chances.applies.size() == 1
        && ability.chances.applies[0].ability == "spark" && ability.chances.applies[0].chance == 0.25,
        "extra effects: ability chances");
    xe::Parsed plain;
    Check(xe::ParseAbility(R"({"id": "bolt", "effects": {"apply_chance": "cast_ability_on_hit:zap", "repeat_chance": -1}})",
              plain, error)
            && plain.chances.applies.size() == 1 && plain.chances.applies[0].chance == 1.0 && plain.chances.repeat == 0.0
            && plain.notes.size() == 1,
        "extra effects: string apply_chance is certain; a bad repeat_chance is noted");
    xe::Parsed none;
    Check(!xe::ParseAbility("[1]", none, error) && !xe::ParseAbility(R"({"name": "x"})", none, error),
        "extra effects: non-abilities refused");

    std::vector<xe::Parsed> amplifiers;
    Check(xe::ParseAmplifiers(R"([
        {"id": "unleash", "bonuses": [{"effect": "damage_per_stacks", "value": 2}, {"effect": "repeat_chance", "value": 0.05}]},
        {"id": "meteors", "bonuses": [{"effect": "apply_chance", "value": "cast_ability_on_hit:core_2_overload", "secondary_value": 0.25}]},
        {"id": "broken", "bonuses": [{"effect": "apply_chance", "value": "overload"}]},
        {"id": "plain", "bonuses": [{"effect": "stun", "value": 1}]}
    ])", amplifiers, error), "extra effects: amplifiers parse");
    Check(amplifiers.size() == 3, "extra effects: amplifiers without chance effects are dropped");
    Check(amplifiers[0].id == "unleash" && amplifiers[0].chances.repeat == 0.05, "extra effects: amplifier repeat");
    Check(amplifiers[1].chances.applies.size() == 1 && amplifiers[1].chances.applies[0].chance == 0.25,
        "extra effects: amplifier apply");
    Check(amplifiers[2].chances.Empty() && amplifiers[2].notes.size() == 1, "extra effects: malformed apply noted");

    xe::Index index;
    index.SetAbility("nova", ability.chances);
    index.SetAmplifier("unleash", amplifiers[0].chances);
    index.SetAmplifier("meteors", amplifiers[1].chances);
    const xe::Chances total = index.Collect("nova", {"unleash", "meteors", "unknown"});
    Check(total.repeat > 0.0999 && total.repeat < 0.1001 && total.applies.size() == 2,
        "extra effects: ability and socketed amplifiers add up");
    Check(index.Collect("other", {}).Empty(), "extra effects: nothing for an unknown ability");
    xe::Chances big;
    big.repeat = 0.8;
    index.SetAbility("big", big);
    index.SetAmplifier("more", big);
    Check(index.Collect("big", {"more"}).repeat == 1.0, "extra effects: repeat chance capped at 100%");
    index.SetAbility("big", xe::Chances{});
    Check(index.Collect("big", {}).Empty(), "extra effects: an empty later set removes the ability");

    // several stackers and triggers in one ability
    xe::Parsed multi;
    Check(xe::ParseAbility(R"({"id": "star", "effects": {"stacker": "charge", "stacker_count": 2, "stacker_target": "self",
        "stackers": [{"stacker": "gravity", "count": 3}, {"stacker": "focus", "target": "self", "chance": 0.5},
                     {"stacker": "bad", "count": 0}, {"count": 1}],
        "triggers": ["drag", {"ability": "spark", "chance": 0.25}, 7],
        "trigger_ability": "surge",
        "apply_chance": [{"value": "cast_ability_on_hit:a", "secondary_value": 0.1}, "cast_ability_on_hit:b"]}})",
              multi, error),
        "extra effects: multi ability parses");
    Check(multi.chances.suppress.size() == 1 && multi.chances.suppress[0] == "charge", "extra effects: own stacker redirected");
    Check(multi.chances.stacks.size() == 3 && multi.chances.stacks[0].stacker == "charge" && multi.chances.stacks[0].count == 2
            && multi.chances.stacks[0].target == xe::StackTarget::Self,
        "extra effects: own stacker goes to the caster with its stacker_count");
    Check(multi.chances.stacks[1].stacker == "gravity" && multi.chances.stacks[1].count == 3
            && multi.chances.stacks[1].target == xe::StackTarget::Target && multi.chances.stacks[1].chance == 1.0,
        "extra effects: a stackers entry defaults to the target, certain");
    Check(multi.chances.stacks[2].target == xe::StackTarget::Self && multi.chances.stacks[2].chance == 0.5,
        "extra effects: a stackers entry on self with a chance");
    Check(multi.chances.applies.size() == 5 && multi.chances.applies[0].ability == "a" && multi.chances.applies[1].ability == "b"
            && multi.chances.applies[2].ability == "drag" && multi.chances.applies[2].chance == 1.0
            && multi.chances.applies[3].ability == "spark" && multi.chances.applies[3].chance == 0.25
            && multi.chances.applies[4].ability == "surge",
        "extra effects: apply_chance list, triggers and trigger_ability all cast");
    Check(multi.notes.size() == 3, "extra effects: bad stackers / triggers entries are noted");
    xe::Parsed keyed;
    Check(xe::ParseAbility(R"({"id": "step", "effects": {"stacker_count": 1, "stacker_target": "self"},
        "effects_keys": {"stacker": "charge"}})", keyed, error)
            && keyed.chances.suppress.size() == 1 && keyed.chances.stacks.size() == 1 && keyed.chances.stacks[0].count == 1,
        "extra effects: stacker_target reads effects_keys.stacker");
    xe::Parsed native;
    Check(xe::ParseAbility(R"({"id": "pin", "effects": {"stacker_count": 3, "stacker_target": "enemy"},
        "effects_keys": {"stacker": "gravity"}})", native, error)
            && native.chances.Empty() && native.notes.empty(),
        "extra effects: stacker_target enemy is the game's own behaviour");
    xe::Parsed orphan;
    Check(xe::ParseAbility(R"({"id": "x", "effects": {"stacker_target": "self"}})", orphan, error)
            && orphan.chances.Empty() && orphan.notes.size() == 1,
        "extra effects: stacker_target without a stacker is noted");
    Check(xe::MentionsExtraKeys(R"("stackers": [])") && xe::MentionsExtraKeys(R"("trigger_ability": "x")")
            && !xe::MentionsExtraKeys(R"("stacker": "x")"),
        "extra effects: file pre-filter");
    xe::Index stackIndex;
    stackIndex.SetAbility("star", multi.chances);
    Check(stackIndex.Suppresses() && !index.Suppresses(), "extra effects: index knows when the stack primitive is needed");
    const xe::Chances stars = stackIndex.Collect("star", {});
    Check(stars.stacks.size() == 3 && stars.suppress.size() == 1 && stars.CastsSomething(), "extra effects: collect keeps stacks");
    xe::Chances onlyStacks;
    onlyStacks.stacks.push_back(xe::Stack{});
    Check(!onlyStacks.Empty() && !onlyStacks.CastsSomething(), "extra effects: stacks alone cast nothing");

    // summons that scale with the summoner's Magic Power
    xe::Parsed summoner;
    Check(xe::ParseAbility(R"({"id": "surge", "effects": {"summon_count": 1, "summon_magic_stacker": "empower",
        "summon_magic_ratio": 0.5}})", summoner, error)
            && summoner.chances.summonStacker == "empower" && summoner.chances.summonRatio == 0.5
            && !summoner.chances.Empty() && !summoner.chances.CastsSomething(),
        "extra effects: summon_magic_stacker and ratio");
    xe::Parsed badRatio;
    Check(xe::ParseAbility(R"({"id": "s", "effects": {"summon_magic_stacker": "e", "summon_magic_ratio": -1}})", badRatio,
              error)
            && badRatio.chances.summonRatio == 1.0 && badRatio.notes.size() == 1,
        "extra effects: a bad summon_magic_ratio is noted, 1 used");
    Check(xe::MentionsExtraKeys(R"("summon_magic_stacker": "x")"), "extra effects: pre-filter sees summon_magic_stacker");
    xe::Index summonIndex;
    summonIndex.SetAbility("surge", summoner.chances);
    Check(summonIndex.Summons() && !index.Summons() && summonIndex.Collect("surge", {}).summonStacker == "empower",
        "extra effects: index knows summon abilities");
    Check(xe::SummonStacks(25, 0.5) == 12 && xe::SummonStacks(0, 1.0) == 0 && xe::SummonStacks(-3, 1.0) == 0
            && xe::SummonStacks(5000, 1.0) == xe::MaximumStackCount,
        "extra effects: summon stacks = floor(Magic Power x ratio), capped");

    // stacks that cast more than once
    std::vector<xe::StackCasts> rules;
    std::vector<std::string> notes;
    Check(xe::ParseStackCasts(R"([
        {"id": "surge_cast", "max_stacks": 1, "on_max_stacks_cast": "surge", "casts_per_stacks": 4, "max_casts": 40},
        {"id": "plain", "max_stacks": 1, "on_max_stacks_cast": "x"},
        {"id": "big", "max_stacks": 5, "on_max_stacks_cast": "x", "casts_per_stacks": 2},
        {"id": "no_cast", "max_stacks": 1, "casts_per_stacks": 2},
        {"id": "zero", "max_stacks": 1, "on_max_stacks_cast": "x", "casts_per_stacks": 0}
    ])", rules, notes, error), "extra effects: stack casts parse");
    Check(rules.size() == 1 && rules[0].stacker == "surge_cast" && rules[0].ability == "surge" && rules[0].perStacks == 4
            && rules[0].maxCasts == xe::MaximumStackCasts,
        "extra effects: casts_per_stacks rule, max_casts capped at 16");
    Check(notes.size() == 3, "extra effects: casts_per_stacks needs a max_stacks 1 trigger stacker with a whole count");
    Check(xe::CastsForStacks(0, rules[0]) == 0 && xe::CastsForStacks(3, rules[0]) == 1 && xe::CastsForStacks(9, rules[0]) == 2
            && xe::CastsForStacks(1000, rules[0]) == xe::MaximumStackCasts,
        "extra effects: casts = stacks / N, at least 1, at most max_casts");
    std::vector<xe::StackCasts> noneRules;
    Check(xe::ParseStackCasts("not json, no key", noneRules, notes, error) && noneRules.empty(),
        "extra effects: a stacker file without casts_per_stacks is not parsed");
    xe::Index castIndex;
    castIndex.SetStackCasts(rules[0]);
    Check(!castIndex.Empty() && castIndex.StackCastRules() == 1 && castIndex.FindStackCasts("surge_cast") != nullptr
            && castIndex.FindStackCasts("plain") == nullptr && castIndex.FindStackCasts(nullptr) == nullptr,
        "extra effects: index finds stack-cast rules");

    xe::ChainBudget chains;
    int taken = 0;
    while (chains.Take(7) && taken < 100) ++taken;
    Check(taken == xe::MaximumChainCasts && chains.Take(8), "extra effects: chain budget per caster");
    chains.RealCast(7);
    Check(chains.Take(7), "extra effects: a real cast refills the chain budget");

    std::uint64_t state = 12345;
    bool inRange = true;
    for (int i = 0; i < 1000; ++i)
    {
        const double u = xe::NextUniform(state);
        inRange = inRange && u >= 0.0 && u < 1.0;
    }
    Check(inRange, "extra effects: uniform rolls stay in [0,1)");
    Check(xe::Rolls(0.25, 0.1) && !xe::Rolls(0.25, 0.3) && !xe::Rolls(0.0, 0.0), "extra effects: roll decisions");
}
