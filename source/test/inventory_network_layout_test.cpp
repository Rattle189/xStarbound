#include "StarConfiguration.hpp"
#include "StarFile.hpp"
#include "StarItem.hpp"
#include "StarItemDatabase.hpp"
#include "StarNetElementSystem.hpp"
#include "StarPlayerInventory.hpp"
#include "StarRoot.hpp"
#include "StarVersion.hpp"

#include "gtest/gtest.h"

using namespace Star;

namespace {

class InventoryNetworkLayoutTest : public testing::Test {
protected:
  static void SetUpTestSuite() {
    path = File::temporaryFileName();
    write("assets/base/_metadata", R"({"name": "base", "priority": -9999})");
    write("assets/base/currencies.config", "{}");
    write("assets/base/codex.config", R"({"defaultItemConfig": {}})");
    write("assets/base/items/defaultParameters.config",
        R"({"defaultMaxStack": 1000, "missingIcon": "", "defaultPrice": 0, "pickupSounds": [], "defaultTimeToLive": 300})");
    write("assets/base/items/thing.item",
        R"({"itemName": "thing", "rarity": "common", "inventoryIcon": [], "category": "junk", "price": 0, "shortdescription": "", "description": ""})");
    // The «real» inventory here is bigger than vanilla's, while the networked one is vanilla-sized.
    write("assets/base/player.config", R"({"inventoryFilters": {"mainBag": {}, "foodBag": {}, "extraBag": {}, "serverBag": {}}, "inventory": {
      "itemBags": {"mainBag": {"priority": 1, "size": 120}, "foodBag": {"priority": 2, "size": 120}, "extraBag": {"priority": 3, "size": 10}},
      "customBarGroups": 3, "customBarIndexes": 10,
      "networkedItemBags": {"mainBag": {"priority": 1, "size": 40}, "foodBag": {"priority": 2, "size": 40}},
      "networkedCustomBarGroups": 2, "networkedCustomBarIndexes": 6}})");
    write("assets/xsb/_metadata", strf(R"({{"name": "xSBassets", "version": "{}", "priority": -9998}})", xSbAssetVersionString));
    File::makeDirectoryRecursive(File::relativeTo(path, "storage"));

    Root::Settings settings;
    settings.assetsSettings.assetTimeToLive = 60.0f;
    settings.assetsSettings.audioDecompressLimit = 4.0f;
    settings.assetsSettings.workerPoolSize = 1;
    settings.assetsSettings.luaGcPause = 100.0f;
    settings.assetsSettings.luaGcStepMultiplier = 100.0f;
    settings.assetDirectories = {File::relativeTo(path, "assets")};
    settings.defaultConfiguration = JsonObject{{"inventorySpoofing", true}, {"safeScripts", true}, {"scriptRecursionLimit", 100},
        {"scriptInstructionLimit", 10000000}, {"scriptProfilingEnabled", false}, {"scriptInstructionMeasureInterval", 10000},
        {"inventory", JsonObject{{"pickupToActionBar", false}}}};
    settings.storageDirectory = File::relativeTo(path, "storage");
    settings.logFileBackups = 0;
    settings.logLevel = LogLevel::Error;
    settings.quiet = true;
    settings.maxModDataSize = 1024 * 1024;
    root = make_unique<Root>(settings);
  }

  void SetUp() override {
    root->configuration()->set("inventorySpoofing", true);
    PlayerInventory::setServerNetworkLayout({});
  }

  static void TearDownTestSuite() {
    root.reset();
    File::removeDirectoryRecursive(path);
  }

  static void write(String const& file, String const& content) {
    String full = File::relativeTo(path, file);
    File::makeDirectoryRecursive(File::dirName(full));
    File::writeFile(content, full);
  }

  static ItemPtr thing(uint64_t count) {
    return Root::singleton().itemDatabase()->item(ItemDescriptor("thing", count));
  }

  static InventoryNetworkLayout serverLayout() {
    InventoryNetworkLayout layout;
    layout.itemBags = {{"mainBag", 80}, {"foodBag", 80}, {"serverBag", 5}};
    layout.customBarGroups = 2;
    layout.customBarIndexes = 8;
    return layout;
  }

  // An inventory at the other end of the connection, surrounded by other elements to catch misaligned reads.
  struct Endpoint {
    Endpoint() : inventory(nullptr) {
      group.addNetElement(&inventory);
      group.addNetElement(&trailer);
    }
    PlayerInventory inventory;
    NetElementString trailer;
    NetElementTopGroup group;
  };

  static String path;
  static unique_ptr<Root> root;
};

String InventoryNetworkLayoutTest::path;
unique_ptr<Root> InventoryNetworkLayoutTest::root;

} // namespace

TEST_F(InventoryNetworkLayoutTest, JsonRoundTripAndValidation) {
  auto layout = serverLayout();
  EXPECT_TRUE(InventoryNetworkLayout::fromJson(Json::parse(layout.toJson().repr())) == layout);

  auto json = layout.toJson();
  EXPECT_THROW(InventoryNetworkLayout::fromJson(Json()), StarException);
  EXPECT_THROW(InventoryNetworkLayout::fromJson("nonsense"), StarException);
  EXPECT_THROW(InventoryNetworkLayout::fromJson(json.set("customBarGroups", 0)), StarException);
  EXPECT_THROW(InventoryNetworkLayout::fromJson(json.set("customBarIndexes", 256)), StarException);
  EXPECT_THROW(InventoryNetworkLayout::fromJson(json.set("itemBags", JsonObject{{"mainBag", 1000000000}})), StarException);
  EXPECT_THROW(InventoryNetworkLayout::fromJson(json.set("itemBags", JsonObject{{"mainBag", -1}})), StarException);
}

TEST_F(InventoryNetworkLayoutTest, ConfiguredLayoutFollowsSpoofingSetting) {
  auto spoofed = PlayerInventory::configuredNetworkLayout();
  EXPECT_EQ(spoofed.itemBags.get("mainBag"), 40u);
  EXPECT_EQ(spoofed.customBarIndexes, 6);

  root->configuration()->set("inventorySpoofing", false);
  auto real = PlayerInventory::configuredNetworkLayout();
  EXPECT_EQ(real.itemBags.get("mainBag"), 120u);
  EXPECT_EQ(real.itemBags.get("extraBag"), 10u);
  EXPECT_EQ(real.customBarGroups, 3);
}

TEST_F(InventoryNetworkLayoutTest, ExistingPlayerAdoptsServerLayout) {
  Endpoint client;
  client.trailer.set("before");
  client.inventory.setItem(BagSlot("mainBag", 3), thing(3));
  client.inventory.setItem(BagSlot("mainBag", 70), thing(70));
  client.inventory.setItem(BagSlot("mainBag", 110), thing(110));
  client.inventory.setItem(BagSlot("extraBag", 1), thing(1));
  client.group.writeNetState(); // As if already used on another server.

  PlayerInventory::setServerNetworkLayout(serverLayout());
  client.inventory.updateNetworkLayout();
  EXPECT_TRUE(client.inventory.networkLayout() == serverLayout());

  // The real inventory is untouched.
  EXPECT_EQ(client.inventory.itemsAt(BagSlot("mainBag", 110))->count(), 110u);
  EXPECT_EQ(client.inventory.itemsAt(BagSlot("extraBag", 1))->count(), 1u);
  EXPECT_EQ(client.inventory.customBarIndexes(), 10);

  // Anyone else on the server uses the server's layout, and gets everything that fits.
  Endpoint remote;
  auto full = client.group.writeNetState();
  remote.group.readNetState(full.first);
  EXPECT_EQ(remote.trailer.get(), "before");
  EXPECT_EQ(remote.inventory.itemsAt(BagSlot("mainBag", 3))->count(), 3u);
  EXPECT_EQ(remote.inventory.itemsAt(BagSlot("mainBag", 70))->count(), 70u);
  EXPECT_FALSE(remote.inventory.itemsAt(BagSlot("mainBag", 110)));

  // Later changes also arrive, including ones just past the layout used before.
  client.inventory.setItem(BagSlot("mainBag", 79), thing(79));
  client.trailer.set("after");
  auto delta = client.group.writeNetState(full.second);
  remote.group.readNetState(delta.first);
  EXPECT_EQ(remote.trailer.get(), "after");
  EXPECT_EQ(remote.inventory.itemsAt(BagSlot("mainBag", 79))->count(), 79u);

  // Leaving for a server that doesn't announce a layout restores the configured one.
  PlayerInventory::setServerNetworkLayout({});
  client.inventory.updateNetworkLayout();
  EXPECT_TRUE(client.inventory.networkLayout() == PlayerInventory::configuredNetworkLayout());
  Endpoint vanillaSized;
  vanillaSized.group.readNetState(client.group.writeNetState().first);
  EXPECT_EQ(vanillaSized.trailer.get(), "after");
}

TEST_F(InventoryNetworkLayoutTest, SpoofingClientMatchesNonSpoofingServer) {
  // The server has spoofing off, so its layout is its real one.
  root->configuration()->set("inventorySpoofing", false);
  auto announced = PlayerInventory::configuredNetworkLayout().toJson();
  Endpoint server;

  root->configuration()->set("inventorySpoofing", true);
  Endpoint client;
  client.trailer.set("aligned");
  client.inventory.setItem(BagSlot("foodBag", 119), thing(5));
  EXPECT_FALSE(client.inventory.networkLayout() == server.inventory.networkLayout());

  PlayerInventory::setServerNetworkLayout(InventoryNetworkLayout::fromJson(announced));
  client.inventory.updateNetworkLayout();
  server.group.readNetState(client.group.writeNetState().first);
  EXPECT_EQ(server.trailer.get(), "aligned");
  EXPECT_EQ(server.inventory.itemsAt(BagSlot("foodBag", 119))->count(), 5u);
}
