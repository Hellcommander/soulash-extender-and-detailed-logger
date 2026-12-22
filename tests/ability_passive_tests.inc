// Included inside the anonymous namespace of tests.cpp (uses Check/failures).
// Tests for the AbilityPassives plugin's pure parts: code location
// (plugins/common/ability_passive_layout.hpp) and the grant rules
// (plugins/common/ability_passive_rules.hpp).

// ---- synthetic game image with the byte sequences of build 526b6ab4 ---------
struct PassiveImage
{
    static constexpr std::size_t Size = 0x3000;
    static constexpr std::size_t OnCast = 0x200;
    static constexpr std::size_t Collector = 0x400;
    static constexpr std::size_t Rebuild = 0x1000;
    static constexpr std::size_t Check = 0x2000;
    static constexpr std::size_t Copy = 0x2100;
    static constexpr std::size_t Grow = 0x2200;
    static constexpr std::size_t Other = 0x2300;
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

    explicit PassiveImage(std::size_t secondCheckTarget = Check, bool withCallSite = true)
    {
        // on-cast trigger routine: Collect(..., 117, 9)
        if (withCallSite)
        {
            std::size_t at = Put(OnCast, {0xC7, 0x44, 0x24, 0x28, 0x09, 0x00, 0x00, 0x00, 0xC7, 0x44, 0x24, 0x20, 0x75,
                0x00, 0x00, 0x00, 0x44, 0x8B, 0xCF, 0x4C, 0x8B, 0xC3, 0x48, 0x8D, 0x54, 0x24, 0x40, 0xE8});
            Rel(at, Collector);
        }

        // collector
        std::size_t at = Put(Collector, {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
            0x48, 0x8D, 0x6C, 0x24, 0xF1});
        at = Put(Collector + 0x49, {0x41, 0xB8, 0x3F, 0x00, 0x00, 0x00, 0x41, 0x8B, 0xD1, 0x49, 0x8B, 0xCF, 0xE8});
        Rel(at, Other);
        at = Put(Collector + 0x95, {0x80, 0x7F, 0x68, 0x00, 0x74, 0x08, 0x48, 0x8B, 0xCF, 0xE8});
        at = Rel(at, Rebuild);
        Put(at, {0x4C, 0x8B, 0x47, 0x70});
        Put(Collector + 0x15A, {0x48, 0x8B, 0x45, 0xC7, 0x4C, 0x8B, 0x78, 0x48});
        at = Put(Collector + 0x1C8, {0x4C, 0x8B, 0xCF, 0x44, 0x8B, 0xC3, 0x49, 0x8B, 0xD7, 0xE8});
        at = Rel(at, Check);
        at = Put(at, {0x84, 0xC0, 0x74, 0x37, 0x48, 0x8B, 0x45, 0xEF, 0x48, 0x3B, 0x45, 0xF7, 0x74, 0x15,
            0x48, 0x8B, 0xD7, 0x48, 0x8B, 0xC8, 0xE8});
        at = Rel(at, Copy);
        at = Put(at, {0x48, 0x81, 0x45, 0xEF, 0xB8, 0x00, 0x00, 0x00, 0xEB, 0x18,
            0x4C, 0x8B, 0xC7, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x4D, 0xE7, 0xE8});
        Rel(at, Grow);
        at = Put(Collector + 0x4FF, {0x4C, 0x8B, 0xCE, 0x44, 0x8B, 0x45, 0xB7, 0x49, 0x8B, 0xD5, 0xE8});
        Rel(at, secondCheckTarget);

        // index rebuild: effect rows at Passive+0xA0 (node +0xE0), 0x70 apart
        Put(Rebuild + 0x13B, {0x4C, 0x8B, 0xBE, 0xE0, 0x00, 0x00, 0x00});
        Put(Rebuild + 0x506, {0x49, 0x83, 0xC7, 0x70});

        for (std::size_t function : {Check, Copy, Grow, Other})
        {
            Put(function, {0x48, 0x89, 0x5C, 0x24, 0x08, 0xC3});
        }
    }
};

// The same collector as compiled in 0.10.7 (48b8f5cf): no frame pointer,
// system in r12, out vector at rsp+0x58; same callees.
void WritePassiveCollector0107(PassiveImage& image)
{
    using P = PassiveImage;
    std::fill(image.bytes.begin() + P::Collector, image.bytes.begin() + P::Collector + 0x700, std::uint8_t{0xCC});
    std::size_t at = image.Put(P::Collector, {0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41,
        0x57, 0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00});
    at = image.Put(P::Collector + 0x45, {0x41, 0xB8, 0x3F, 0x00, 0x00, 0x00, 0x41, 0x8B, 0xD1, 0x49, 0x8B, 0xCF, 0xE8});
    image.Rel(at, P::Other);
    at = image.Put(P::Collector + 0xC8, {0x41, 0x80, 0x7C, 0x24, 0x68, 0x00, 0x74, 0x08, 0x49, 0x8B, 0xCC, 0xE8});
    at = image.Rel(at, P::Rebuild);
    image.Put(at, {0x4D, 0x8B, 0x44, 0x24, 0x70});
    image.Put(P::Collector + 0x19A, {0x4D, 0x8B, 0x74, 0x24, 0x48});
    at = image.Put(P::Collector + 0x212, {0x4C, 0x8B, 0xCF, 0x45, 0x8B, 0xC6, 0x48, 0x8B, 0x54, 0x24, 0x38, 0x49, 0x8B,
        0xCC, 0xE8});
    at = image.Rel(at, P::Check);
    at = image.Put(at, {0x84, 0xC0, 0x74, 0x39, 0x48, 0x8B, 0x44, 0x24, 0x60, 0x48, 0x3B, 0x44, 0x24, 0x68, 0x74, 0x16,
        0x48, 0x8B, 0xD7, 0x48, 0x8B, 0xC8, 0xE8});
    at = image.Rel(at, P::Copy);
    at = image.Put(at, {0x48, 0x81, 0x44, 0x24, 0x60, 0xB8, 0x00, 0x00, 0x00, 0xEB, 0x17,
        0x4C, 0x8B, 0xC7, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x4C, 0x24, 0x58, 0xE8});
    image.Rel(at, P::Grow);
    at = image.Put(P::Collector + 0x5A9, {0x4C, 0x8B, 0xCE, 0x44, 0x8B, 0x44, 0x24, 0x30, 0x48, 0x8B, 0x54, 0x24, 0x38,
        0x49, 0x8B, 0xCC, 0xE8});
    image.Rel(at, P::Check);
}

void TestAbilityPassiveLayout()
{
    using namespace soulash_plugins;
    {
        PassiveImage image;
        WritePassiveCollector0107(image);
        const PassiveCollectorLayout layout = LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size());
        Check(layout.verified && layout.collector == image.bytes.data() + PassiveImage::Collector
                && layout.check == image.bytes.data() + PassiveImage::Check
                && layout.copy == image.bytes.data() + PassiveImage::Copy
                && layout.grow == image.bytes.data() + PassiveImage::Grow
                && layout.rebuild == image.bytes.data() + PassiveImage::Rebuild,
            "passive layout: the 0.10.7 collector shape is verified with the same callees");
        image.bytes[PassiveImage::Collector + 0x5A9 + 17] ^= 0x10;   // second check calls something else
        Check(!LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size()).verified,
            "passive layout: 0.10.7 shape refuses when the two check calls disagree");
    }
    {
        PassiveImage image;
        const PassiveCollectorLayout layout = LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size());
        Check(layout.verified, "passive layout: verified on the synthetic image");
        Check(layout.collector == image.bytes.data() + PassiveImage::Collector, "passive layout: collector");
        Check(layout.check == image.bytes.data() + PassiveImage::Check, "passive layout: condition check");
        Check(layout.copy == image.bytes.data() + PassiveImage::Copy, "passive layout: copy constructor");
        Check(layout.grow == image.bytes.data() + PassiveImage::Grow, "passive layout: vector append");
        Check(layout.rebuild == image.bytes.data() + PassiveImage::Rebuild, "passive layout: index rebuild");
        Check(layout.failure[0] == '\0', "passive layout: no failure text");
    }
    {
        PassiveImage image(PassiveImage::Other);
        const PassiveCollectorLayout layout = LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size());
        Check(!layout.verified, "passive layout: refuses when the two check calls disagree");
        Check(layout.collector == nullptr, "passive layout: nothing reported when refused");
    }
    {
        PassiveImage image(PassiveImage::Check, false);
        const PassiveCollectorLayout layout = LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size());
        Check(!layout.verified, "passive layout: refuses without the effect-117 call site");
    }
    {
        PassiveImage image;
        image.bytes[PassiveImage::Rebuild + 0x506 + 3] = 0x68;   // rows no longer 0x70 apart
        const PassiveCollectorLayout layout = LocatePassiveCollectorLayout(image.bytes.data(), image.bytes.size());
        Check(!layout.verified, "passive layout: refuses when the effect row stride differs");
    }
    const PassiveCollectorLayout none = LocatePassiveCollectorLayout(nullptr, 0);
    Check(!none.verified, "passive layout: no image");
}

void TestAbilityPassiveRules()
{
    namespace ap = soulash_plugins::ability_passives;
    {
        ap::Index index;
        ap::FileResult result;
        std::string error;
        const bool ok = ap::ParseFile(R"({"grants": [
            {"ability": "trance", "passives": ["trance_crit", "trance_cast"]},
            {"ability": "rage", "passives": ["rage_thorns"], "min_stacks": 3},
            {"ability": "", "passives": ["x"]},
            {"ability": "bad_stacks", "passives": ["x"], "min_stacks": 0},
            {"ability": "bad_list", "passives": []},
            {"ability": "bad_item", "passives": ["ok", 5]},
            7
        ]})", "mod_a", index, result, error);
        Check(ok, "passive rules: file parses");
        Check(result.grants == 3, "passive rules: three grants read");
        Check(result.skipped == 5, "passive rules: five bad entries skipped");
        Check(result.notes.size() == 5, "passive rules: one note per skipped entry");
        Check(index.Abilities() == 2 && index.Grants() == 3, "passive rules: index counts");
        const auto* trance = index.Find("trance");
        Check(trance != nullptr && trance->size() == 2 && (*trance)[0].passive == "trance_crit"
            && (*trance)[0].minStacks == 1 && (*trance)[0].mod == "mod_a", "passive rules: trance grants");
        const auto* rage = index.Find("rage");
        Check(rage != nullptr && rage->size() == 1 && (*rage)[0].minStacks == 3, "passive rules: min_stacks kept");
        Check(index.Find("bad_item") == nullptr && index.Find("missing") == nullptr, "passive rules: bad ids absent");
        Check(index.Find(nullptr) == nullptr, "passive rules: null id");

        // A second mod adds to the same ability; a repeated passive keeps the lower min_stacks.
        ap::FileResult second;
        Check(ap::ParseFile(R"({"grants": [{"ability": "rage", "passives": ["rage_thorns", "rage_regen"], "min_stacks": 2}]})",
                  "mod_b", index, second, error),
            "passive rules: second file parses");
        rage = index.Find("rage");
        Check(rage != nullptr && rage->size() == 2 && (*rage)[0].minStacks == 2 && (*rage)[1].passive == "rage_regen",
            "passive rules: grants merge across mods");
        Check(index.Grants() == 4, "passive rules: duplicate passive not counted twice");
    }
    {
        ap::Index index;
        ap::FileResult result;
        std::string error;
        Check(!ap::ParseFile("[1, 2]", "m", index, result, error) && !error.empty(), "passive rules: array root refused");
        Check(!ap::ParseFile("{\"grant\": []}", "m", index, result, error), "passive rules: missing grants refused");
        Check(!ap::ParseFile("{", "m", index, result, error), "passive rules: broken JSON refused");
        Check(index.Empty(), "passive rules: nothing added from refused files");
    }
    {
        ap::Grant grant;
        grant.minStacks = 3;
        Check(ap::Holds(grant, true, 0), "passive rules: active effect holds");
        Check(!ap::Holds(grant, false, 2), "passive rules: too few stacks");
        Check(ap::Holds(grant, false, 3), "passive rules: enough stacks");
    }
}
