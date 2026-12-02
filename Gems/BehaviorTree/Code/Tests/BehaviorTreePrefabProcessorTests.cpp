/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <BehaviorTreeComponent.h>
#include <BehaviorTreePrefabProcessor.h>

#include <AzTest/AzTest.h>
#include <AzCore/Serialization/SerializeContext.h>
#include <AzCore/std/containers/vector.h>
#include <AzCore/std/optional.h>
#include <AzCore/std/utility/move.h>
#include <AzFramework/Components/TransformComponent.h>
#include <AzFramework/Spawnable/Spawnable.h>
#include <AzFramework/Spawnable/SpawnableAssetHandler.h>
#include <AzToolsFramework/Prefab/PrefabSystemComponentInterface.h>
#include <AzToolsFramework/Prefab/Spawnable/PrefabCatchmentProcessor.h>
#include <AzToolsFramework/Prefab/Spawnable/PrefabDocument.h>
#include <AzToolsFramework/Prefab/Spawnable/PrefabProcessorContext.h>
#include <AzToolsFramework/UnitTest/AzToolsFrameworkTestHelpers.h>

#include <algorithm>

namespace UnitTest
{
    using AzToolsFramework::Prefab::Instance;
    using AzToolsFramework::Prefab::PrefabConversionUtils::PrefabDocument;
    using AzToolsFramework::Prefab::PrefabConversionUtils::PrefabProcessorContext;

    class BehaviorTreePrefabProcessorTests : public ToolsApplicationFixture<false>
    {
    public:
        using TreeSourceAsset = BehaviorTree::BehaviorTreePrefabProcessor::TreeSourceAsset;
        using TreeSourceLookup = BehaviorTree::BehaviorTreePrefabProcessor::TreeSourceLookup;
        using AliasResolver = BehaviorTree::BehaviorTreePrefabProcessor::AliasResolver;

        void SetUpEditorFixtureImpl() override
        {
            GetApplication()->RegisterComponentDescriptor(BehaviorTree::BehaviorTreeComponent::CreateDescriptor());
        }

        static AZStd::unique_ptr<Instance> CreatePrefabInstance(
            const AZStd::string& name, const AZStd::vector<AZ::Entity*>& entities, AZ::Entity* container)
        {
            auto* prefabSystem = AZ::Interface<AzToolsFramework::Prefab::PrefabSystemComponentInterface>::Get();
            if (!prefabSystem)
            {
                return {};
            }
            const AZStd::string path = AZStd::string::format("BehaviorTreeTests/%s.prefab", name.c_str());
            AZStd::vector<AZStd::unique_ptr<Instance>> nestedInstances;
            return prefabSystem->CreatePrefab(
                entities, AZStd::move(nestedInstances), path.c_str(), AZStd::unique_ptr<AZ::Entity>(container));
        }

        static AZStd::optional<PrefabDocument> CreatePrefabDocument(
            const AZStd::string& name, const AZStd::vector<AZ::Entity*>& entities, AZ::Entity* container)
        {
            auto* prefabSystem = AZ::Interface<AzToolsFramework::Prefab::PrefabSystemComponentInterface>::Get();
            AZStd::unique_ptr<Instance> sourceInstance = CreatePrefabInstance(name, entities, container);
            if (!prefabSystem || !sourceInstance)
            {
                return AZStd::nullopt;
            }

            AzToolsFramework::Prefab::PrefabDom prefabDom;
            prefabDom.CopyFrom(prefabSystem->FindTemplateDom(sourceInstance->GetTemplateId()), prefabDom.GetAllocator());
            PrefabDocument document(name);
            if (!document.SetPrefabDom(AZStd::move(prefabDom)))
            {
                return AZStd::nullopt;
            }
            return AZStd::optional<PrefabDocument>(AZStd::move(document));
        }

        static AZ::Entity* AddTreeEntity(
            AZStd::vector<AZ::Entity*>& entities, const AZ::EntityId& parent, const char* name, const char* treeFile)
        {
            auto* entity = aznew AZ::Entity(name);
            auto* transform = entity->CreateComponent<AzFramework::TransformComponent>();
            transform->SetParent(parent);
            auto* component = entity->CreateComponent<BehaviorTree::BehaviorTreeComponent>();
            component->SetConfiguration(treeFile, 0.0f, true, false);
            entities.push_back(entity);
            return entity;
        }

        static AZ::Data::AssetId GetLevelSpawnableAssetId(const AZ::Uuid& sourceUuid, const char* prefabName)
        {
            const AZStd::string productName =
                AZStd::string(prefabName) + AzFramework::Spawnable::DotFileExtension;
            return AZ::Data::AssetId(sourceUuid, AzFramework::SpawnableAssetHandler::BuildSubId(productName));
        }

        static void ExpectSingleNoLoadDependency(
            const PrefabProcessorContext& context, const AZ::Data::AssetId& spawnableAssetId,
            const AZ::Data::AssetId& treeAssetId)
        {
            const auto& dependencies = context.GetRegisteredProductAssetDependencies();
            ASSERT_EQ(dependencies.size(), 1);
            ASSERT_EQ(dependencies.begin()->first, spawnableAssetId);
            EXPECT_EQ(dependencies.begin()->second.m_assetId, treeAssetId);
            EXPECT_EQ(dependencies.begin()->second.m_loadBehavior, AZ::Data::AssetLoadBehavior::NoLoad);
        }

        static void ConfigureProcessor(
            BehaviorTree::BehaviorTreePrefabProcessor& processor,
            AZStd::vector<AZStd::string>& lookedUpPaths,
            TreeSourceLookup lookup,
            AliasResolver aliasResolver = {})
        {
            processor.m_projectPath = "/proj";
            processor.m_treeSourceLookup =
                [&lookedUpPaths, lookup = AZStd::move(lookup)](const AZStd::string& path) mutable
                -> AZStd::optional<TreeSourceAsset>
            {
                lookedUpPaths.push_back(path);
                return lookup ? lookup(path) : AZStd::nullopt;
            };
            processor.m_aliasResolver = aliasResolver
                ? AZStd::move(aliasResolver)
                : AliasResolver([](const AZStd::string&) -> AZStd::optional<AZStd::string> { return AZStd::nullopt; });
        }

        static void AddSingleTreePrefab(
            PrefabProcessorContext& context, const AZStd::string& name, const char* treeFile)
        {
            AZStd::vector<AZ::Entity*> entities;
            auto* container = aznew AZ::Entity("Container");
            const AZ::EntityId containerId = container->GetId();
            container->CreateComponent<AzFramework::TransformComponent>();
            AddTreeEntity(entities, containerId, "TreeEntity", treeFile);

            auto prefab = CreatePrefabDocument(name, entities, container);
            ASSERT_TRUE(prefab.has_value());
            ASSERT_TRUE(context.AddPrefab(AZStd::move(*prefab)));
        }

        static AZStd::optional<AZStd::string> GetSpawnableTreeFile(
            const PrefabProcessorContext& context, const AZ::Data::AssetId& spawnableAssetId)
        {
            for (const auto& product : context.GetProcessedObjects())
            {
                if (product.GetAsset().GetId() == spawnableAssetId)
                {
                    const auto* spawnable = azrtti_cast<const AzFramework::Spawnable*>(&product.GetAsset());
                    if (!spawnable)
                    {
                        return AZStd::nullopt;
                    }

                    for (const auto& entity : spawnable->GetEntities())
                    {
                        if (entity)
                        {
                            if (const auto* component = entity->FindComponent<BehaviorTree::BehaviorTreeComponent>())
                            {
                                return component->GetTreeFile();
                            }
                        }
                    }
                }
            }
            return AZStd::nullopt;
        }

        static void ExpectSpawnableTreeFile(
            PrefabProcessorContext& context, const AZ::Data::AssetId& spawnableAssetId, const char* expectedTreeFile)
        {
            AzToolsFramework::Prefab::PrefabConversionUtils::PrefabCatchmentProcessor catchment;
            catchment.Process(context);
            ASSERT_TRUE(context.HasCompletedSuccessfully());
            const AZStd::optional<AZStd::string> treeFile = GetSpawnableTreeFile(context, spawnableAssetId);
            ASSERT_TRUE(treeFile.has_value());
            EXPECT_EQ(*treeFile, expectedTreeFile);
        }
    };

    TEST_F(BehaviorTreePrefabProcessorTests, ProjectRelativeTreeLooksUpProjectPathAndKeepsPath)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        AddSingleTreePrefab(context, "TreeLevel", "AI/Guard.json");

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "/proj/AI/Guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ "/proj/AI/Guard.json" };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "TreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "AI/Guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, GemRelativeTreeFallsBackToScanFolderRelativeLookup)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        AddSingleTreePrefab(context, "GemTreeLevel", "AI/Guard.json");

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "AI/Guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ "/proj/AI/Guard.json", "AI/Guard.json" };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "GemTreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "AI/Guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, ProductsPathLooksUpSuffixWithoutRewriting)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        AddSingleTreePrefab(context, "ProductsTreeLevel", "@products@/ai/guard.json");

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "ai/guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "ai/guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ "ai/guard.json" };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "ProductsTreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "@products@/ai/guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, AbsoluteTreePathIsRewrittenInSpawnable)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        constexpr const char* absoluteTreePath = "/engine/Gems/X/Assets/AI/Guard.json";
        AddSingleTreePrefab(context, "AbsoluteTreeLevel", absoluteTreePath);

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "/engine/Gems/X/Assets/AI/Guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ absoluteTreePath };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "AbsoluteTreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "AI/Guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, ResolvedAliasTreePathIsRewrittenInSpawnable)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        constexpr const char* aliasedTreePath = "@engroot@/Gems/X/Assets/AI/Guard.json";
        constexpr const char* absoluteTreePath = "/engine/Gems/X/Assets/AI/Guard.json";
        AddSingleTreePrefab(context, "AliasedTreeLevel", aliasedTreePath);

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        AZStd::vector<AZStd::string> resolvedAliases;
        ConfigureProcessor(
            processor, lookedUpPaths,
            [&treeAssetId](const AZStd::string& path)
            {
                return path == absoluteTreePath
                    ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                    : AZStd::nullopt;
            },
            [&resolvedAliases, absoluteTreePath](const AZStd::string& path) -> AZStd::optional<AZStd::string>
            {
                resolvedAliases.push_back(path);
                return path == aliasedTreePath ? AZStd::optional<AZStd::string>(absoluteTreePath) : AZStd::nullopt;
            });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ absoluteTreePath };
        const AZStd::vector<AZStd::string> expectedAliases{ aliasedTreePath };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        EXPECT_EQ(resolvedAliases, expectedAliases);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "AliasedTreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "AI/Guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, WindowsAbsoluteTreePathNormalizesSeparators)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        AddSingleTreePrefab(context, "WindowsTreeLevel", "C:\\Game\\Assets\\AI\\Guard.json");

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "C:/Game/Assets/AI/Guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ "C:/Game/Assets/AI/Guard.json" };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        const AZ::Data::AssetId spawnableAssetId = GetLevelSpawnableAssetId(sourceUuid, "WindowsTreeLevel");
        ExpectSingleNoLoadDependency(context, spawnableAssetId, treeAssetId);
        ExpectSpawnableTreeFile(context, spawnableAssetId, "AI/Guard.json");
    }

    TEST_F(BehaviorTreePrefabProcessorTests, AbsolutePathOutsideScanFoldersDoesNotFailProcessing)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        constexpr const char* absoluteTreePath = "/outside/Assets/AI/Missing.json";
        AddSingleTreePrefab(context, "MissingAbsoluteTreeLevel", absoluteTreePath);

        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [](const AZStd::string&) -> AZStd::optional<TreeSourceAsset>
        {
            return AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ absoluteTreePath };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        EXPECT_TRUE(context.GetRegisteredProductAssetDependencies().empty());
        EXPECT_TRUE(context.HasCompletedSuccessfully());
        ExpectSpawnableTreeFile(
            context, GetLevelSpawnableAssetId(sourceUuid, "MissingAbsoluteTreeLevel"), absoluteTreePath);
    }

    TEST_F(BehaviorTreePrefabProcessorTests, UnresolvableAliasSkipsLookupAndDoesNotFailProcessing)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        constexpr const char* aliasedTreePath = "@unknown@/AI/Missing.json";
        AddSingleTreePrefab(context, "MissingAliasTreeLevel", aliasedTreePath);

        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(
            processor, lookedUpPaths,
            [](const AZStd::string&) -> AZStd::optional<TreeSourceAsset> { return AZStd::nullopt; },
            [](const AZStd::string&) -> AZStd::optional<AZStd::string> { return AZStd::nullopt; });
        processor.Process(context);

        EXPECT_TRUE(lookedUpPaths.empty());
        EXPECT_TRUE(context.GetRegisteredProductAssetDependencies().empty());
        EXPECT_TRUE(context.HasCompletedSuccessfully());
        ExpectSpawnableTreeFile(context, GetLevelSpawnableAssetId(sourceUuid, "MissingAliasTreeLevel"), aliasedTreePath);
    }

    TEST_F(BehaviorTreePrefabProcessorTests, SharedTreePathRegistersOneDependencyAndLookupSequence)
    {
        const AZ::Uuid sourceUuid = AZ::Uuid::CreateRandom();
        PrefabProcessorContext context(sourceUuid);
        AZStd::vector<AZ::Entity*> entities;
        auto* container = aznew AZ::Entity("Container");
        const AZ::EntityId containerId = container->GetId();
        container->CreateComponent<AzFramework::TransformComponent>();
        AddTreeEntity(entities, containerId, "FirstTreeEntity", "AI/Guard.json");
        AddTreeEntity(entities, containerId, "SecondTreeEntity", "AI/Guard.json");

        auto prefab = CreatePrefabDocument("SharedTreeLevel", entities, container);
        ASSERT_TRUE(prefab.has_value());
        ASSERT_TRUE(context.AddPrefab(AZStd::move(*prefab)));

        const AZ::Data::AssetId treeAssetId(AZ::Uuid::CreateRandom(), 7);
        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [&treeAssetId](const AZStd::string& path)
        {
            return path == "/proj/AI/Guard.json"
                ? AZStd::optional<TreeSourceAsset>(TreeSourceAsset{ treeAssetId, "AI/Guard.json" })
                : AZStd::nullopt;
        });
        processor.Process(context);

        const AZStd::vector<AZStd::string> expectedPaths{ "/proj/AI/Guard.json" };
        EXPECT_EQ(lookedUpPaths, expectedPaths);
        ExpectSingleNoLoadDependency(context, GetLevelSpawnableAssetId(sourceUuid, "SharedTreeLevel"), treeAssetId);
    }

    TEST_F(BehaviorTreePrefabProcessorTests, EmptyTreePathRegistersNoDependency)
    {
        PrefabProcessorContext context(AZ::Uuid::CreateRandom());
        AZStd::vector<AZ::Entity*> entities;
        auto* container = aznew AZ::Entity("Container");
        const AZ::EntityId containerId = container->GetId();
        container->CreateComponent<AzFramework::TransformComponent>();
        AddTreeEntity(entities, containerId, "EmptyTreeEntity", "");

        auto prefab = CreatePrefabDocument("EmptyTreeLevel", entities, container);
        ASSERT_TRUE(prefab.has_value());
        ASSERT_TRUE(context.AddPrefab(AZStd::move(*prefab)));

        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [](const AZStd::string&) -> AZStd::optional<TreeSourceAsset>
        {
            return AZStd::nullopt;
        });
        processor.Process(context);

        EXPECT_TRUE(lookedUpPaths.empty());
        EXPECT_TRUE(context.GetRegisteredProductAssetDependencies().empty());
    }

    TEST_F(BehaviorTreePrefabProcessorTests, InvalidTreeAssetIdRegistersNoDependencyOrError)
    {
        PrefabProcessorContext context(AZ::Uuid::CreateRandom());
        AZStd::vector<AZ::Entity*> entities;
        auto* container = aznew AZ::Entity("Container");
        const AZ::EntityId containerId = container->GetId();
        container->CreateComponent<AzFramework::TransformComponent>();
        AddTreeEntity(entities, containerId, "InvalidTreeEntity", "AI/Missing.json");

        auto prefab = CreatePrefabDocument("InvalidTreeLevel", entities, container);
        ASSERT_TRUE(prefab.has_value());
        ASSERT_TRUE(context.AddPrefab(AZStd::move(*prefab)));

        BehaviorTree::BehaviorTreePrefabProcessor processor;
        AZStd::vector<AZStd::string> lookedUpPaths;
        ConfigureProcessor(processor, lookedUpPaths, [](const AZStd::string&) -> AZStd::optional<TreeSourceAsset>
        {
            return AZStd::nullopt;
        });
        processor.Process(context);

        EXPECT_TRUE(context.GetRegisteredProductAssetDependencies().empty());
        EXPECT_TRUE(context.HasCompletedSuccessfully());
    }

    TEST_F(BehaviorTreePrefabProcessorTests, ReflectsQualifiedPrefabProcessorTypeName)
    {
        AZ::SerializeContext serializeContext;
        BehaviorTree::BehaviorTreePrefabProcessor::Reflect(&serializeContext);

        const auto classIds =
            serializeContext.FindClassId(AZ::Crc32("BehaviorTree::BehaviorTreePrefabProcessor"));
        EXPECT_NE(
            std::find(
                classIds.begin(), classIds.end(),
                azrtti_typeid<BehaviorTree::BehaviorTreePrefabProcessor>()),
            classIds.end());
    }
} // namespace UnitTest

AZ_TOOLS_UNIT_TEST_HOOK(DEFAULT_UNIT_TEST_ENV);
