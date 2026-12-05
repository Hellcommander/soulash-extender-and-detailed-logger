// Included inside the anonymous namespace of tests.cpp (uses Check/failures).
// Tests for the EffectValues plugin's pure parts: code location
// (plugins/common/effect_values_layout.hpp) and the value rules
// (plugins/common/effect_values_rules.hpp).

struct ValuesImage
{
    static constexpr std::size_t Size = 0x1000;
    static constexpr std::size_t Tick = 0x100;
    static constexpr std::size_t PerStack = 0x300;
    static constexpr std::size_t Secondary = 0x600;
    static constexpr std::size_t Third = 0x700;
    static constexpr std::size_t Other = 0x800;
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

    void Getter(std::size_t at, std::uint8_t mapOffset)
    {
        at = Put(at, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
            0x02, 0x8B, 0xD9, 0x48, 0x8B, 0xB0, 0x48, 0x01, 0x00, 0x00, 0x48, 0x8B, 0xB8, 0x40, 0x01, 0x00, 0x00});
        Put(at + 0x10, {0x4C, 0x8B, 0x80, mapOffset, 0x00, 0x00, 0x00});
    }

    explicit ValuesImage(std::size_t perStackThird = Third, std::uint8_t secondaryMap = 0x98)
    {
        std::size_t at = Put(Tick, {0x48, 0x8B, 0xD6, 0xB9, 0x3F, 0x00, 0x00, 0x00, 0xE8});
        at = Rel(at, Secondary);
        at = Put(at, {0x48, 0x8B, 0xF0, 0xB8, 0x0A, 0x00, 0x00, 0x00, 0x85, 0xF6, 0x75, 0x07, 0x41, 0x83, 0xFC, 0x08,
            0x0F, 0x45, 0xF0, 0x4C, 0x8B, 0x64, 0x24, 0x78, 0x49, 0x8B, 0xD4, 0xB9, 0x3F, 0x00, 0x00, 0x00, 0xE8});
        Rel(at, Third);
        at = Put(PerStack, {0x83, 0x3F, 0x66, 0x75, 0x72, 0x49, 0x8B, 0xD7, 0xB9, 0x66, 0x00, 0x00, 0x00, 0xE8});
        at = Rel(at, Secondary);
        at = Put(at, {0x48, 0x8B, 0xD8, 0x49, 0x8B, 0xD7, 0x8B, 0x0F, 0xE8});
        Rel(at, perStackThird);
        Getter(Secondary, secondaryMap);
        Getter(Third, 0xA8);
        Getter(Other, 0xA8);
    }
};

void TestEffectValuesLayout()
{
    using namespace soulash_plugins;
    {
        ValuesImage image;
        const EffectValuesLayout layout = LocateEffectValuesLayout(image.bytes.data(), image.bytes.size());
        Check(layout.verified, "effect values layout: verified on the synthetic image");
        Check(layout.secondary == image.bytes.data() + ValuesImage::Secondary, "effect values layout: secondary getter");
        Check(layout.third == image.bytes.data() + ValuesImage::Third, "effect values layout: third getter");
    }
    {
        ValuesImage image(ValuesImage::Other);
        Check(!LocateEffectValuesLayout(image.bytes.data(), image.bytes.size()).verified,
            "effect values layout: refuses when the two routines call different getters");
    }
    {
        ValuesImage image(ValuesImage::Third, 0xA8);
        Check(!LocateEffectValuesLayout(image.bytes.data(), image.bytes.size()).verified,
            "effect values layout: refuses a secondary getter that reads the wrong amplifier map");
    }
    Check(!LocateEffectValuesLayout(nullptr, 0).verified, "effect values layout: no image");
}

void TestEffectValuesRules()
{
    namespace ev = soulash_plugins::effect_values;
    ev::Index index;
    ev::FileResult result;
    std::string error;
    const bool ok = ev::ParseFile(R"({"abilities": {
        "drain": {"consume_tick_damage": {"secondary_value": "heal", "third_value": 0.25}},
        "ward": {"resistance": {"secondary_value": "frost"}, "resistance_percent": {"secondary_value": "true"}},
        "heart": {"effect_per_stack": {"secondary_value": "stun", "third_value": 0.04}},
        "mark": {"vulnerable": {"secondary_value": "self"}, "thorns": {"secondary_value": 3},
                 "damage_bonus_percent": {"secondary_value": "bleed"}, "increase_effect": {"secondary_value": 0.5}},
        "bad": {"resistance": {"secondary_value": "lava"}, "thorns": {"secondary_value": 1.5},
                "bleed": {"secondary_value": 2}, "resistance_percent": {"third_value": 1},
                "consume_tick_damage": {"secondary_value": "poison"}, "stun": 4, "fear": {}},
        "notobject": 5
    }})", index, result, error);
    Check(ok, "effect values rules: file parses");
    Check(result.values == 10, "effect values rules: ten values read");
    Check(result.skipped == 8, "effect values rules: eight bad values skipped");
    Check(result.abilities == 4, "effect values rules: four abilities with values");

    std::uint32_t raw = 0;
    Check(index.Secondary("drain", 0x3F, raw) && raw == 4, "effect values rules: heal -> 4");
    Check(index.Third("drain", 0x3F, raw) && raw == ev::FloatBits(0.25), "effect values rules: third value as float bits");
    Check(index.Secondary("ward", 0x0D, raw) && raw == 2, "effect values rules: frost -> damage type 2");
    Check(index.Secondary("ward", 0x49, raw) && raw == 9, "effect values rules: true -> damage type 9");
    Check(index.Secondary("heart", 0x66, raw) && raw == 39, "effect values rules: stun -> effect id 39");
    Check(index.Third("heart", 0x66, raw) && raw == ev::FloatBits(0.04), "effect values rules: per-stack amount");
    Check(index.Secondary("mark", 0x42, raw) && raw == 5, "effect values rules: self -> target 5");
    Check(index.Secondary("mark", 0x46, raw) && raw == 3, "effect values rules: thorns int");
    Check(index.Secondary("mark", 0x40, raw) && raw == 46, "effect values rules: bleed -> effect id 46");
    Check(index.Secondary("mark", 0x41, raw) && raw == ev::FloatBits(0.5), "effect values rules: increase_effect float");
    Check(!index.Secondary("bad", 0x0D, raw) && !index.Secondary("bad", 0x46, raw), "effect values rules: bad values absent");
    Check(!index.Secondary("drain", 0x0D, raw) && !index.Secondary("missing", 0x3F, raw) && !index.Secondary(nullptr, 0x3F, raw),
        "effect values rules: absent values");

    Check(ev::Merge(7, true, 4) == 7, "effect values rules: an amplifier's value wins");
    Check(ev::Merge(0, true, 4) == 4, "effect values rules: the ability's own value fills in");
    Check(ev::Merge(0, false, 4) == 0, "effect values rules: nothing when the ability has none");

    ev::Index empty;
    Check(!ev::ParseFile("{\"abilities\": []}", empty, result, error), "effect values rules: abilities must be an object");
    Check(!ev::ParseFile("[]", empty, result, error), "effect values rules: array root refused");
    Check(empty.Empty(), "effect values rules: nothing added from refused files");
}
