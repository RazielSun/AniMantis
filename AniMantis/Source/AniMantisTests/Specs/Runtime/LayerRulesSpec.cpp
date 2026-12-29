// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS
#include "AniMantisSettings.h"
#include "AniMantisTestLayerClasses.h"
#include "Animation/AnimSequence.h"
#include "CQTest.h"
#include "Support/AniMantisRuntimeTestUtils.h"

/**
 * LinkAnimClassLayers on an AniMantis mesh goes through UAniMantisSettings::LayerRules. One
 * rule on the item-layers base class serves every child: the layer graph is linked with the clip the linked class's
 * defaults hold at the mapped property path, and UnlinkAnimClassLayers resets the layer.
 */
namespace FAniMantisLayerRulesSpecPrivate
{
	using namespace AniMantisRuntimeTest;
}

using namespace FAniMantisLayerRulesSpecPrivate;

TEST_CLASS_WITH_FLAGS(FAniMantisLayerRulesSpec, "AniMantis.Runtime.LayerRules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	FActorTestSpawner Spawner;

	TEST_METHOD(ALinkedLayerClassLinksItsGraphWithTheClipsOfItsDefaults)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Layer = WriteGraph(TEXT("layer_rule_layer"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Idle\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = WriteGraph(TEXT("layer_rule_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Fall" play_rate="0"/>
  </graph>
</animantis>
)"));
		const FString LandOnly = WriteGraph(TEXT("layer_rule_land"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Land\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"));
		UAnimSequence* Land = LoadObject<UAnimSequence>(nullptr, *FString::Printf(TEXT("%s/Unarmed/Jump/MM_Land.MM_Land"), Anims));
		ASSERT_THAT(IsNotNull(Land));

		// The rule names the base class; the child's defaults hold the weapon's clip.
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisLayerRule> SavedRules = Settings->LayerRules;
		FAniMantisLayerRule& Rule = Settings->LayerRules.AddDefaulted_GetRef();
		Rule.LayerClass = UAniMantisTestLayersBase::StaticClass();
		Rule.Layers.Add(TEXT("L"), Layer);
		Rule.Resources.Add(TEXT("Idle"), TEXT("Clips.Forward"));
		Rule.Resources.Add(TEXT("Fall"), TEXT("Breaks[3]")); // holds nothing: the graph keeps its own (and Fall is not in use)
		UAniMantisTestLayersChild* Defaults = GetMutableDefault<UAniMantisTestLayersChild>();
		Defaults->Clips.Forward = Land;
		ON_SCOPE_EXIT
		{
			Settings->LayerRules = SavedRules;
			Defaults->Clips.Forward = nullptr;
		};

		ACharacter& Character = SpawnManny(Spawner);
		ACharacter& Reference = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		UAniMantisGraphComponent& ReferenceGraph = AddComponent(Reference);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		{ const bool bActivated = ReferenceGraph.UseGraphFile(*Reference.GetMesh(), LandOnly); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(ReferenceGraph))); }
		auto Hand = [](ACharacter& Who) { return Who.GetMesh()->GetSocketTransform(TEXT("hand_r"), RTS_Component).GetLocation(); };

		Character.GetMesh()->LinkAnimClassLayers(UAniMantisTestLayersChild::StaticClass());
		ASSERT_THAT(IsFalse(Component.GetLinkedLayer(TEXT("L")).IsEmpty(), TEXT("the rule linked the layer graph")));
		Step(Character, 10);
		Step(Reference, 10);
		const double Linked = FVector::Dist(Hand(Character), Hand(Reference));

		Character.GetMesh()->UnlinkAnimClassLayers(UAniMantisTestLayersChild::StaticClass());
		ASSERT_THAT(IsTrue(Component.GetLinkedLayer(TEXT("L")).IsEmpty(), TEXT("unlinking the class resets the layer")));
		Step(Character, 10);
		const double Unlinked = FVector::Dist(Hand(Character), Hand(Reference));
		AddInfo(FString::Printf(TEXT("hand_r against the Land reference: %.2f cm linked (Land from the child's defaults), %.2f cm unlinked (Fall)"), Linked, Unlinked));
		ASSERT_THAT(IsTrue(Linked < 0.5, TEXT("the layer plays the clip of the linked class's defaults")));
		ASSERT_THAT(IsTrue(Unlinked > 5.0, TEXT("unlinked, the layer passes the host's own pose")));

		// A class no rule names links nothing.
		ASSERT_THAT(IsFalse(Component.LinkLayerClass(UAnimInstance::StaticClass())));
	}

	// Two classes on one layer graph; unlinking the one linked first must not reset the other's layer, and a class
	// whose layers did not all link is not the last linked class.
	TEST_METHOD(UnlinkingAClassLeavesAnotherClasssLayerOnTheSameGraph)
	{
		if (!HasMannequin()) { AddInfo(TEXT("skipped: no /Game/Characters/Mannequins in this project")); return; }
		const FString Layer = WriteGraph(TEXT("layer_rule_shared"), TEXT("<animantis version=\"2\">\n") + UnarmedResources()
			+ TEXT("  <graph output=\"P\">\n    <sequence id=\"P\" asset=\"Idle\" play_rate=\"0\"/>\n  </graph>\n</animantis>\n"));
		const FString Host = WriteGraph(TEXT("layer_rule_shared_host"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Fall" play_rate="0"/>
  </graph>
</animantis>
)"));
		UAniMantisSettings* Settings = GetMutableDefault<UAniMantisSettings>();
		const TArray<FAniMantisLayerRule> SavedRules = Settings->LayerRules;
		FAniMantisLayerRule& Rule = Settings->LayerRules.AddDefaulted_GetRef();
		Rule.LayerClass = UAniMantisTestLayersBase::StaticClass();
		Rule.Layers.Add(TEXT("L"), Layer);
		ON_SCOPE_EXIT { Settings->LayerRules = SavedRules; };

		ACharacter& Character = SpawnManny(Spawner);
		UAniMantisGraphComponent& Component = AddComponent(Character);
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.LinkLayerClass(UAniMantisTestLayersChild::StaticClass())));
		ASSERT_THAT(IsTrue(Component.LinkLayerClass(UAniMantisTestLayersOther::StaticClass())));
		ASSERT_THAT(IsTrue(Component.UnlinkLayerClass(UAniMantisTestLayersChild::StaticClass())));
		ASSERT_THAT(IsFalse(Component.GetLinkedLayer(TEXT("L")).IsEmpty(), TEXT("unlinking the first class reset the second class's layer")));
		ASSERT_THAT(IsTrue(Component.GetLastLinkedLayerClass() == UAniMantisTestLayersOther::StaticClass()));
		ASSERT_THAT(IsTrue(Component.UnlinkLayerClass(UAniMantisTestLayersOther::StaticClass())));
		ASSERT_THAT(IsTrue(Component.GetLinkedLayer(TEXT("L")).IsEmpty(), TEXT("unlinking the owner resets the layer")));

		// A layer the host lacks: the link fails in part, and the class is not recorded as linked.
		Rule.Layers.Add(TEXT("Nope"), Layer);
		ASSERT_THAT(IsFalse(Component.LinkLayerClass(UAniMantisTestLayersChild::StaticClass())));
		ASSERT_THAT(IsTrue(Component.GetLastLinkedLayerClass() == nullptr, FString::Printf(TEXT("a partly failed class is the last linked: %s"),
			*GetNameSafe(Component.GetLastLinkedLayerClass()))));
		Rule.Layers.Remove(TEXT("Nope"));

		// A switch to another graph, or a release, leaves no class linked; an unlink then resets nothing.
		const FString Other = WriteGraph(TEXT("layer_rule_shared_other"), TEXT("<animantis version=\"2\">\n") + UnarmedResources() + TEXT(R"(  <graph output="L">
    <layer id="L" source="Base"/>
    <sequence id="Base" asset="Land" play_rate="0"/>
  </graph>
</animantis>
)"));
		ASSERT_THAT(IsTrue(Component.LinkLayerClass(UAniMantisTestLayersChild::StaticClass())));
		{ const bool bSwitched = Component.UseGraphFile(*Character.GetMesh(), Other); ASSERT_THAT(IsTrue(bSwitched, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.GetLastLinkedLayerClass() == nullptr, FString::Printf(TEXT("after a graph switch the last linked class is %s"),
			*GetNameSafe(Component.GetLastLinkedLayerClass()))));
		ASSERT_THAT(IsTrue(Component.LinkLayerClass(UAniMantisTestLayersOther::StaticClass())));
		ASSERT_THAT(IsTrue(Component.DeactivateGraph()));
		{ const bool bActivated = Component.UseGraphFile(*Character.GetMesh(), Host); ASSERT_THAT(IsTrue(bActivated, *DiagnosticsOf(Component))); }
		ASSERT_THAT(IsTrue(Component.GetLastLinkedLayerClass() == nullptr, FString::Printf(TEXT("after a release the last linked class is %s"),
			*GetNameSafe(Component.GetLastLinkedLayerClass()))));
	}
};

#endif
