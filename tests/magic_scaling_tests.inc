// Included inside the anonymous namespace of tests.cpp (uses Check/failures).
// Tests for the MagicScaling plugin's pure parts: code location
// (plugins/common/magic_scaling_layout.hpp) and which abilities opt in
// (plugins/common/magic_scaling_rules.hpp).

// ---- synthetic game image with the byte sequences of build 526b6ab4 ---------
struct MagicImage
{
    static constexpr std::size_t Size = 0x3000;
    static constexpr std::size_t UseAbility = 0x400;
    static constexpr std::size_t Dispatch = 0x600;
    static constexpr std::size_t Bleed = 0x800;
    static constexpr std::size_t Knockback = 0x1000;
    static constexpr std::size_t Strength = 0x1800;
    static constexpr std::size_t Endurance = 0x1880;
    static constexpr std::size_t Intelligence = 0x1900;
    static constexpr std::size_t Magic = 0x1980;
    // where the stat call sites start, relative to their routine
    static constexpr std::size_t BleedStats = 0x3BE;
    static constexpr std::size_t KnockbackStats = 0x5D9;
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(Size, 0xCC);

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

    std::size_t Prologue(std::size_t at)
    {
        at = Put(at, {0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
            0x48, 0x8D, 0xA8, 0x78, 0xFE, 0xFF, 0xFF});
        return Put(at, {0x90, 0x90, 0x90, 0x90});
    }

    MagicImage()
    {
        // UseAbility::update -> dispatcher
        std::size_t at = UseAbility + 0x20;
        at = Put(at, {0x4C, 0x8B, 0x4D, 0xF0, 0x45, 0x8B, 0x09, 0x4D, 0x8B, 0xC5, 0x41, 0x8B, 0xD6, 0x4C, 0x8B, 0x64, 0x24,
            0x50, 0x49, 0x8B, 0x4C, 0x24, 0x08, 0xE8});
        at = Rel(at, Dispatch);
        Put(at, {0xC3});

        // dispatcher -> knockback, bleed
        at = Dispatch + 0x10;
        at = Put(at, {0x45, 0x8B, 0xCD, 0x4D, 0x8B, 0xC4, 0x41, 0x8B, 0xD7, 0x48, 0x8B, 0xCE, 0xE8});
        at = Rel(at, Knockback);
        at = Put(at, {0xE9, 0x00, 0x00, 0x00, 0x00});
        at = Put(at, {0x45, 0x8B, 0xCD, 0x4D, 0x8B, 0xC4, 0x41, 0x8B, 0xD7, 0x48, 0x8B, 0xCE, 0xE8});
        at = Rel(at, Bleed);
        Put(at, {0xC3});

        // bleed routine
        at = Prologue(Bleed);
        at = Put(Bleed + 0x80, {0x8B, 0x08, 0x83, 0xF9, 0x2E, 0x75, 0x06, 0x44, 0x8B, 0x70, 0x04, 0xEB, 0x0B, 0x45, 0x0F,
            0xB6, 0xE4, 0x83, 0xF9, 0x5C, 0x45, 0x0F, 0x44, 0xE0});
        at = Put(Bleed + BleedStats, {0x41, 0x8B, 0xD5, 0x49, 0x8B, 0xCF, 0xE8});
        at = Rel(at, Strength);
        at = Put(at, {0x8B, 0xD8, 0x41, 0x8B, 0xD6, 0x49, 0x8B, 0xCF, 0xE8});
        at = Rel(at, Endurance);
        Put(at, {0xC3});

        // knockback routine
        Prologue(Knockback);
        Put(Knockback + 0xE0, {0x8B, 0x08, 0x83, 0xF9, 0x17, 0x75, 0x06, 0x44, 0x8B, 0x40, 0x04, 0xEB, 0x0B, 0x83, 0xF9,
            0x43, 0x75, 0x06, 0xF3, 0x44, 0x0F, 0x10, 0x48, 0x04});
        at = Put(Knockback + KnockbackStats, {0x41, 0x8B, 0xD4, 0x49, 0x8B, 0xCE, 0xE8});
        at = Rel(at, Endurance);
        at = Put(at, {0x8B, 0xD8, 0x44, 0x8B, 0x7C, 0x24, 0x50, 0x41, 0x8B, 0xD7, 0x49, 0x8B, 0xCE, 0xE8});
        at = Rel(at, Strength);
        Put(at, {0x2B, 0xC3, 0x66, 0x0F, 0x6E, 0xC0, 0xC3});

        // stat getters: call GetStatistics; mov esi,[rax+offset]
        Put(Strength, {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x70, 0x08, 0xC3});
        Put(Endurance, {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x70, 0x0C, 0xC3});
        Put(Intelligence, {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x70, 0x14, 0xC3});

        // Magic Power: prologue, then Intelligence / 2
        at = Put(Magic, {0x40, 0x53, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x28, 0x01, 0x00, 0x00});
        while (at < Magic + 0x20) at = Put(at, {0x90});
        at = Put(at, {0x44, 0x8B, 0xFA, 0x4C, 0x8B, 0xF1, 0xE8});
        at = Rel(at, Intelligence);
        Put(at, {0x99, 0x41, 0xB8, 0x1E, 0x00, 0x00, 0x00, 0x2B, 0xC2, 0x49, 0x8B, 0xCE, 0xD1, 0xF8, 0xC3});
    }

    const std::uint8_t* At(std::size_t offset) const { return bytes.data() + offset; }

    soulash_plugins::MagicScalingLayout Locate(bool withAnchor = true) const
    {
        return soulash_plugins::LocateMagicScalingLayout(bytes.data(), bytes.size(), withAnchor ? At(UseAbility) : nullptr);
    }
};

void TestMagicScalingLayout()
{
    {
        // 0.10.7 (48b8f5cf): mov r9d,[rdi+1A0h] replaces mov r9,[rbp-10h]; mov r9d,[r9].
        MagicImage image;
        image.Put(MagicImage::UseAbility + 0x20, {0x44, 0x8B, 0x8F, 0xA0, 0x01, 0x00, 0x00});
        const auto layout = image.Locate();
        Check(layout.verified && layout.bleedRoutine == image.At(MagicImage::Bleed)
                && layout.knockbackRoutine == image.At(MagicImage::Knockback),
            "magic layout: 0.10.7 dispatcher call is found");
    }
    {
        MagicImage image;
        const auto layout = image.Locate();
        Check(layout.verified, "magic layout: synthetic image verifies");
        Check(layout.failure[0] == '\0', "magic layout: no note when both routines are found");
        Check(layout.bleedRoutine == image.At(MagicImage::Bleed), "magic layout: bleed routine start");
        Check(layout.knockbackRoutine == image.At(MagicImage::Knockback), "magic layout: knockback routine start");
        Check(layout.strength == image.At(MagicImage::Strength), "magic layout: Strength getter");
        Check(layout.endurance == image.At(MagicImage::Endurance), "magic layout: Endurance getter");
        Check(layout.magicPower == image.At(MagicImage::Magic), "magic layout: Magic Power getter");
        Check(layout.bleedStrengthReturn == image.At(MagicImage::Bleed + MagicImage::BleedStats + 11),
            "magic layout: bleed Strength call returns right after its call");
        Check(layout.knockbackStrengthReturn == image.At(MagicImage::Knockback + MagicImage::KnockbackStats + 29),
            "magic layout: knockback Strength call returns right after its call");
    }
    {
        MagicImage image;
        Check(!image.Locate(false).verified, "magic layout: no UseAbility anchor -> not verified");
    }
    {
        MagicImage image;
        image.bytes[MagicImage::Knockback + 0xE0 + 4] = 0x18;   // knockback id 0x17 -> 0x18
        const auto layout = image.Locate();
        Check(layout.verified && layout.bleedRoutine != nullptr && layout.knockbackRoutine == nullptr,
            "magic layout: a missing knockback routine leaves bleed working");
        Check(layout.failure[0] != '\0', "magic layout: a note names the missing knockback routine");
    }
    {
        MagicImage image;
        image.bytes[MagicImage::Dispatch + 0x10 + 0x0D + 4 + 5 + 0x0D] ^= 0x01;   // dispatcher no longer calls Bleed
        const auto layout = image.Locate();
        Check(layout.bleedRoutine == nullptr, "magic layout: a bleed routine the dispatcher does not call is rejected");
    }
    {
        MagicImage image;
        image.bytes[MagicImage::Strength + 13] = 0x10;   // Strength getter reads +0x10 (Dexterity)
        Check(!image.Locate().verified, "magic layout: a getter reading another statistic is rejected");
    }
    {
        MagicImage image;
        // knockback calls a different "Strength" than bleed
        image.Rel(MagicImage::Knockback + MagicImage::KnockbackStats + 25, MagicImage::Intelligence);
        Check(!image.Locate().verified, "magic layout: routines disagreeing on the getters are rejected");
    }
    {
        MagicImage image;
        image.bytes[MagicImage::Magic + 0x20 + 14] = 0x1F;   // mov r8d,1Fh instead of 1Eh
        Check(!image.Locate().verified, "magic layout: a changed Magic Power getter is rejected");
    }
    {
        MagicImage image;
        image.bytes[MagicImage::Bleed - 1] = 0x90;   // no int3 padding before the prologue
        const auto layout = image.Locate();
        Check(layout.bleedRoutine == nullptr, "magic layout: a routine start must follow int3 padding");
    }
}

void TestMagicScalingRules()
{
    namespace ms = soulash_plugins::magic_scaling;
    ms::AbilityFlags ability;
    std::string error;
    Check(ms::ParseAbility(R"({"id":"a","effects":{"bleed":15,"bleed_magic":1}})", ability, error)
            && ability.id == "a" && ability.flags == ms::BleedMagic,
        "magic rules: bleed_magic 1 opts bleed in");
    Check(ms::ParseAbility(R"({"id":"b","effects":{"knockback":2,"knockback_magic":true,"bleed_magic":0}})", ability, error)
            && ability.flags == ms::KnockbackMagic,
        "magic rules: true opts in, 0 does not");
    Check(ms::ParseAbility(R"({"id":"c","effects":{"bleed_magic":2,"knockback_magic":1}})", ability, error)
            && ability.flags == (ms::BleedMagic | ms::KnockbackMagic),
        "magic rules: both keys");
    Check(ms::ParseAbility(R"({"id":"d","effects":{"bleed":15}})", ability, error) && ability.flags == 0,
        "magic rules: plain ability has no flags");
    Check(ms::ParseAbility(R"({"id":"e","bleed_magic":1})", ability, error) && ability.flags == 0,
        "magic rules: keys outside effects are ignored");
    Check(ms::ParseAbility(R"({"id":"f","effects":{"bleed_magic":"yes"}})", ability, error) && ability.flags == 0,
        "magic rules: a string value is not on");
    Check(!ms::ParseAbility(R"([1,2])", ability, error), "magic rules: an array is not an ability");
    Check(!ms::ParseAbility(R"({"effects":{"bleed_magic":1}})", ability, error), "magic rules: no id is rejected");
    Check(!ms::ParseAbility(R"({"id":"g",)", ability, error), "magic rules: broken JSON is rejected");

    ms::Index index;
    Check(index.Empty() && index.Flags("a") == 0, "magic index: empty");
    ms::ParseAbility(R"({"id":"a","effects":{"bleed_magic":1}})", ability, error);
    index.Set(ability);
    ms::ParseAbility(R"({"id":"b","effects":{"knockback_magic":1}})", ability, error);
    index.Set(ability);
    Check(index.Flags("a") == ms::BleedMagic && index.Flags("b") == ms::KnockbackMagic && index.Flags("x") == 0,
        "magic index: lookups");
    Check(index.Count(ms::BleedMagic) == 1 && index.Count(ms::KnockbackMagic) == 1, "magic index: counts");
    // An extender variant read after the base file replaces it, also when it drops the key.
    ms::ParseAbility(R"({"id":"a","effects":{"bleed":15}})", ability, error);
    index.Set(ability);
    Check(index.Flags("a") == 0 && index.Count(ms::BleedMagic) == 0, "magic index: a later file without the key clears it");
    ms::ParseAbility(R"({"id":"a","effects":{"bleed_magic":1,"knockback_magic":1}})", ability, error);
    index.Set(ability);
    Check(index.Flags("a") == (ms::BleedMagic | ms::KnockbackMagic), "magic index: a later file adds keys");
    Check(index.Flags(nullptr) == 0, "magic index: null id");

    Check(ms::ScaledStat(true, 12, 30) == 30 && ms::ScaledStat(false, 12, 30) == 12,
        "magic scaling: active uses Magic Power, log keeps Strength");

    ms::CollisionRule collision;
    Check(ms::ParseCollisionRule(R"({"spec":1,"stacker":"momentum","bonus_per_stack":0.05,"max_stacks":6})", collision, error),
        "collision rule accepts Momentum setup");
    Check(ms::ScaleCollisionDamage(20.0f, ms::CollisionBonus(collision, 0)) == 20.0f
        && ms::ScaleCollisionDamage(20.0f, ms::CollisionBonus(collision, 2)) == 22.0f
        && ms::ScaleCollisionDamage(20.0f, ms::CollisionBonus(collision, 99)) == 26.0f
        && ms::ScaleCollisionDamage(0.0f, ms::CollisionBonus(collision, 6)) == 0.0f,
        "collision damage scales per target stack, caps at six, and preserves zero");
    Check(!ms::ParseCollisionRule(R"({"spec":1,"stacker":"momentum","bonus_per_stack":0.05,"max_stacks":2.5})", collision, error),
        "collision rules reject a fractional stack cap");
    std::vector<ms::SummonPowerRule> summons;
    Check(ms::ParseSummonPowerRules(
              R"({"spec":1,"rules":[{"passive":"brood","holder_tags":["5"],"summons":{"wisp":10,"golem":5}}]})",
              summons, error)
        && summons.size() == 1 && summons[0].passive == "brood"
        && ms::SummonPowerBonus(summons[0].summons, {{"wisp", 2}, {"golem", 1}, {"unrelated", 50}}) == 25
        && ms::SummonPowerBonus(summons[0].summons, {{"wisp", 1}}) == 10
        && ms::SummonPowerBonus(summons[0].summons, {}) == 0,
        "summon power uses live counts from matching entity ids");
    Check(!ms::ParseSummonPowerRules(
              R"({"spec":1,"rules":[{"passive":"brood","holder_tags":["5"],"summons":{"wisp":1.5}}]})",
              summons, error), "summon power rejects fractional Magic Power");
}
