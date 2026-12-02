/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include "BehaviorTreePrefabProcessor.h"

#include "BehaviorTreeComponent.h"

#include <AzCore/Asset/AssetManagerBus.h>
#include <AzCore/Debug/Trace.h>
#include <AzCore/IO/FileIO.h>
#include <AzCore/IO/Path/Path.h>
#include <AzCore/Serialization/SerializeContext.h>
#include <AzCore/std/containers/unordered_map.h>
#include <AzCore/std/containers/unordered_set.h>
#include <AzCore/std/containers/vector.h>
#include <AzCore/std/string/string_view.h>
#include <AzCore/std/utility/move.h>
#include <AzCore/Utils/Utils.h>
#include <AzFramework/Spawnable/Spawnable.h>
#include <AzFramework/Spawnable/SpawnableAssetHandler.h>
#include <AzToolsFramework/API/EditorAssetSystemAPI.h>
#include <AzToolsFramework/Prefab/Spawnable/PrefabDocument.h>
#include <AzToolsFramework/Prefab/Spawnable/PrefabProcessorContext.h>

#include <algorithm>

namespace BehaviorTree
{
    using AzToolsFramework::Prefab::PrefabConversionUtils::PrefabDocument;
    using AzToolsFramework::Prefab::PrefabConversionUtils::PrefabProcessor;
    using AzToolsFramework::Prefab::PrefabConversionUtils::PrefabProcessorContext;

    namespace
    {
        void NormalizePathSeparators(AZStd::string& path)
        {
            std::replace(path.begin(), path.end(), '\\', '/');
        }

        AZStd::optional<BehaviorTreePrefabProcessor::TreeSourceAsset> FindTreeSourceAsset(
            const AZStd::string& sourcePath)
        {
            AZ::Data::AssetInfo sourceInfo;
            AZStd::string watchFolder;
            bool sourceInfoFound = false;
            AzToolsFramework::AssetSystemRequestBus::BroadcastResult(
                sourceInfoFound, &AzToolsFramework::AssetSystemRequestBus::Events::GetSourceInfoBySourcePath,
                sourcePath.c_str(), sourceInfo, watchFolder);
            if (!sourceInfoFound || sourceInfo.m_assetId.m_guid.IsNull())
            {
                return AZStd::nullopt;
            }

            // Null-type JSON copy products use the default subId inferred by AssetBuilderSDK.
            AZStd::string relativePath = sourceInfo.m_relativePath;
            NormalizePathSeparators(relativePath);
            return BehaviorTreePrefabProcessor::TreeSourceAsset{
                AZ::Data::AssetId(sourceInfo.m_assetId.m_guid, 0), AZStd::move(relativePath) };
        }

        AZStd::optional<AZStd::string> ResolveTreeAlias(const AZStd::string& aliasedPath)
        {
            AZ::IO::FileIOBase* fileIO = AZ::IO::FileIOBase::GetInstance();
            if (!fileIO)
            {
                return AZStd::nullopt;
            }

            char resolvedPath[AZ::IO::MaxPathLength]{};
            if (!fileIO->ResolvePath(aliasedPath.c_str(), resolvedPath, AZ::IO::MaxPathLength))
            {
                return AZStd::nullopt;
            }

            AZStd::string result(resolvedPath);
            NormalizePathSeparators(result);
            return result;
        }

        struct TreeLookupResult
        {
            AZStd::optional<BehaviorTreePrefabProcessor::TreeSourceAsset> m_sourceAsset;
            bool m_rewritable = false;
            bool m_isAbsoluteOrAlias = false;
            bool m_aliasResolutionFailed = false;
        };
    } // namespace

    BehaviorTreePrefabProcessor::BehaviorTreePrefabProcessor()
        : m_treeSourceLookup(FindTreeSourceAsset)
        , m_aliasResolver(ResolveTreeAlias)
        , m_projectPath(AZ::Utils::GetProjectPath())
    {
    }

    void BehaviorTreePrefabProcessor::Reflect(AZ::ReflectContext* context)
    {
        if (auto* serializeContext = azrtti_cast<AZ::SerializeContext*>(context))
        {
            serializeContext->Class<BehaviorTreePrefabProcessor, PrefabProcessor>()->Version(2);
        }
    }

    void BehaviorTreePrefabProcessor::Process(PrefabProcessorContext& context)
    {
        AZStd::unordered_map<AZStd::string, TreeLookupResult> lookupCache;
        const auto lookupTreeSource = [this](const AZStd::string& normalizedTreePath)
        {
            TreeLookupResult result;
            AZStd::vector<AZStd::string> lookupPaths;
            constexpr AZStd::string_view productsPrefix = "@products@/";

            if (normalizedTreePath.find(productsPrefix) == 0)
            {
                lookupPaths.emplace_back(normalizedTreePath.substr(productsPrefix.size()));
            }
            else if (normalizedTreePath[0] == '@')
            {
                result.m_isAbsoluteOrAlias = true;
                if (m_aliasResolver)
                {
                    AZStd::optional<AZStd::string> resolvedPath = m_aliasResolver(normalizedTreePath);
                    if (resolvedPath && !resolvedPath->empty())
                    {
                        NormalizePathSeparators(*resolvedPath);
                        lookupPaths.emplace_back(AZStd::move(*resolvedPath));
                        result.m_rewritable = true;
                    }
                }

                if (lookupPaths.empty())
                {
                    result.m_aliasResolutionFailed = true;
                    return result;
                }
            }
            else if (normalizedTreePath[0] == '/' || normalizedTreePath.find(':') != AZStd::string::npos)
            {
                result.m_isAbsoluteOrAlias = true;
                result.m_rewritable = true;
                lookupPaths.emplace_back(normalizedTreePath);
            }
            else
            {
                AZStd::string relativePath = normalizedTreePath;
                while (relativePath.find("./") == 0)
                {
                    relativePath.erase(0, 2);
                }

                AZStd::string projectPath = (AZ::IO::Path(m_projectPath) / relativePath).String();
                NormalizePathSeparators(projectPath);
                lookupPaths.emplace_back(AZStd::move(projectPath));
                lookupPaths.emplace_back(AZStd::move(relativePath));
            }

            for (const AZStd::string& lookupPath : lookupPaths)
            {
                if (!m_treeSourceLookup)
                {
                    continue;
                }

                AZStd::optional<TreeSourceAsset> sourceAsset = m_treeSourceLookup(lookupPath);
                if (sourceAsset && sourceAsset->m_productAssetId.IsValid())
                {
                    NormalizePathSeparators(sourceAsset->m_relativePath);
                    result.m_sourceAsset = AZStd::move(sourceAsset);
                    break;
                }
            }

            return result;
        };

        context.ListPrefabs([&context, &lookupCache, &lookupTreeSource](PrefabDocument& document)
        {
            AZStd::vector<AZ::Data::AssetId> treeProductAssetIds;
            AZStd::unordered_set<AZStd::string> uniqueProductAssetIds;
            document.GetInstance().GetAllEntitiesInHierarchy([&](AZStd::unique_ptr<AZ::Entity>& entity)
            {
                if (entity)
                {
                    if (BehaviorTreeComponent* component = entity->FindComponent<BehaviorTreeComponent>())
                    {
                        AZStd::string normalizedTreePath = component->GetTreeFile();
                        NormalizePathSeparators(normalizedTreePath);
                        if (normalizedTreePath.empty())
                        {
                            return true;
                        }

                        auto lookupEntry = lookupCache.find(normalizedTreePath);
                        if (lookupEntry == lookupCache.end())
                        {
                            lookupEntry = lookupCache.emplace(normalizedTreePath, lookupTreeSource(normalizedTreePath)).first;
                        }

                        const TreeLookupResult& lookupResult = lookupEntry->second;
                        if (lookupResult.m_aliasResolutionFailed)
                        {
                            AZ_Warning(
                                "BehaviorTree", false,
                                "Could not resolve tree path alias '%s' in prefab '%s'; files outside asset scan folders "
                                "cannot be included in exported games. Move the tree under the project or a gem Assets/ folder.",
                                component->GetTreeFile().c_str(), document.GetName().c_str());
                        }
                        else if (!lookupResult.m_sourceAsset)
                        {
                            if (lookupResult.m_isAbsoluteOrAlias)
                            {
                                AZ_Warning(
                                    "BehaviorTree", false,
                                    "Could not resolve tree file '%s' in prefab '%s': the path is outside asset scan folders "
                                    "and will not be included in exported games. Move the tree under the project or a gem Assets/ folder.",
                                    component->GetTreeFile().c_str(), document.GetName().c_str());
                            }
                            else
                            {
                                AZ_Warning("BehaviorTree", false, "Could not resolve tree product asset for '%s' in prefab '%s'",
                                    component->GetTreeFile().c_str(), document.GetName().c_str());
                            }
                        }
                        else
                        {
                            const TreeSourceAsset& sourceAsset = *lookupResult.m_sourceAsset;
                            if (lookupResult.m_rewritable)
                            {
                                component->SetTreeFile(sourceAsset.m_relativePath);
                            }

                            const AZStd::string assetIdString = sourceAsset.m_productAssetId.ToString<AZStd::string>();
                            if (uniqueProductAssetIds.insert(assetIdString).second)
                            {
                                treeProductAssetIds.push_back(sourceAsset.m_productAssetId);
                            }
                        }
                    }
                }
                return true;
            });

            std::sort(treeProductAssetIds.begin(), treeProductAssetIds.end());
            const AZStd::string spawnableProductName =
                document.GetName() + AzFramework::Spawnable::DotFileExtension;
            const AZ::Data::AssetId spawnableAssetId(
                context.GetSourceUuid(), AzFramework::SpawnableAssetHandler::BuildSubId(spawnableProductName));

            for (const AZ::Data::AssetId& treeAssetId : treeProductAssetIds)
            {
                context.RegisterProductAssetDependency(
                    spawnableAssetId, treeAssetId, AZ::Data::AssetLoadBehavior::NoLoad);
            }
        });
    }
} // namespace BehaviorTree
