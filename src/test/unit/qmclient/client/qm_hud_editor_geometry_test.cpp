#include <game/client/components/hud_editor.h>

#include <gtest/gtest.h>

TEST(QmHudTransformScale, PositionOnlyElementsIgnoreSavedScale)
{
	for(const int SavedScale : {25, 75, 100, 110, 200, 400})
	{
		SCOPED_TRACE(SavedScale);
		EXPECT_FLOAT_EQ(QmHudEditor::ResolveScale(SavedScale, false), 1.0f);
	}
}

TEST(QmHudTransformScale, ScalableElementsKeepTheirScaleAndBounds)
{
	EXPECT_FLOAT_EQ(QmHudEditor::ResolveScale(125), 1.25f);
	EXPECT_FLOAT_EQ(QmHudEditor::ResolveScale(10), 0.25f);
	EXPECT_FLOAT_EQ(QmHudEditor::ResolveScale(500), 4.0f);
}

TEST(QmHudFrozenTeesEditor, LayoutTokenIsIndependentOfPacketLossAndIsland)
{
	const auto Element = EHudEditorElement::FrozenTees;
	EXPECT_STREQ(QmHudEditor::ElementToken(Element), "frozen_tees");
	EXPECT_EQ(QmHudEditor::ElementFromToken("frozen_tees"), static_cast<int>(Element));
	EXPECT_EQ(QmHudEditor::ElementFromToken("text_info"), static_cast<int>(EHudEditorElement::TextInfo));
	EXPECT_EQ(QmHudEditor::ElementFromToken("media_island"), static_cast<int>(EHudEditorElement::MediaIsland));
}

TEST(QmHudFrozenTeesEditor, FirstWheelStepStartsAtTheDisplayedPosition)
{
	const CUIRect Screen{0.0f, 0.0f, 1000.0f, 600.0f};
	QmHudEditor::SVisibleElement Visible;
	Visible.m_Element = EHudEditorElement::FrozenTees;
	Visible.m_TargetUiRect = {600.0f, 0.0f, 240.0f, 36.0f};
	Visible.m_BaseWidth = Visible.m_TargetUiRect.w;
	Visible.m_BaseHeight = Visible.m_TargetUiRect.h;
	QmHudEditor::SElementState State;
	State.BeginCustomPosition(Visible, Screen);
	ASSERT_TRUE(State.m_HasCustom);
	State.m_ScalePercent = 105;
	const float Width = Visible.m_BaseWidth * State.Scale(Visible.m_Scalable);
	const auto Placement = QmHudEditor::ResolveHorizontalPlacement(Visible.m_HorizontalPlacement,
		State.m_HasCustom, State.m_PosXPermille / (float)QmHudEditor::POSITION_SCALE, 0.0f, Width, 0.0f, Screen.x, Screen.w);
	EXPECT_FLOAT_EQ(Placement.m_Position, 600.0f);
	EXPECT_FLOAT_EQ(Placement.m_Width, 252.0f);
	EXPECT_EQ(State.m_PosYPermille, 0);
}

TEST(QmHudFrozenTeesEditor, ResizingAfterADragKeepsTheSavedEdgeWhenTeamSizeChanges)
{
	const CUIRect Screen{0.0f, 0.0f, 1000.0f, 600.0f};
	QmHudEditor::SVisibleElement Visible;
	Visible.m_Element = EHudEditorElement::FrozenTees;
	Visible.m_TargetUiRect = {760.0f, 150.0f, 240.0f, 36.0f};
	Visible.m_BaseWidth = Visible.m_TargetUiRect.w;
	Visible.m_BaseHeight = Visible.m_TargetUiRect.h;
	QmHudEditor::SElementState State;
	State.BeginCustomPosition(Visible, Screen);
	State.m_ScalePercent = 150;
	Visible.m_TargetUiRect = {600.0f, 0.0f, 120.0f, 36.0f};
	Visible.m_BaseWidth = Visible.m_TargetUiRect.w;
	State.BeginCustomPosition(Visible, Screen);
	const float Width = Visible.m_BaseWidth * State.Scale(Visible.m_Scalable);
	const float X = QmHudEditor::RestoreAxisAnchor(State.m_PosXPermille / (float)QmHudEditor::POSITION_SCALE, Width, Screen.x, Screen.w, 0.0f);
	EXPECT_FLOAT_EQ(X + Width, Screen.w);
	EXPECT_FLOAT_EQ(State.AnchorY(Screen.h), 150.0f);
}

TEST(QmHudHorizontalPlacement, PointAnchorIgnoresAsymmetricVisibleBounds)
{
	for(const float Width : {80.0f, 300.0f, 1000.0f})
	{
		SCOPED_TRACE(Width);
		for(const float Offset : {-600.0f, -30.0f, 20.0f})
		{
			SCOPED_TRACE(Offset);
			const auto Placement = QmHudEditor::ResolveHorizontalPlacement(QmHudEditor::EHorizontalPlacement::TransformOrigin,
				true, 0.35f, 300.0f, Width, Offset, 0.0f, 600.0f);
			EXPECT_FLOAT_EQ(Placement.m_Position, 210.0f);
			EXPECT_FLOAT_EQ(Placement.m_Width, 0.0f);
			EXPECT_FLOAT_EQ(Placement.m_Offset, 0.0f);
		}
	}
}

TEST(QmHudHorizontalPlacement, LockedPositionIgnoresSavedXAndIndependentScreenClamp)
{
	for(const float X : {-100.0f, 200.0f, 550.0f})
	{
		SCOPED_TRACE(X);
		for(const float Stored : {0.0f, 0.2f, 0.7f, 1.0f})
		{
			SCOPED_TRACE(Stored);
			const auto Placement = QmHudEditor::ResolveHorizontalPlacement(QmHudEditor::EHorizontalPlacement::DefaultPosition,
				true, Stored, X, 150.0f, 0.0f, 0.0f, 600.0f, 10.0f, 10.0f);
			EXPECT_FLOAT_EQ(Placement.m_Position, X);
		}
	}
}

TEST(QmHudHorizontalPlacement, VisibleBoundsRetainSavedPositionClampingAndDefaultMargins)
{
	const auto Saved = QmHudEditor::ResolveHorizontalPlacement(QmHudEditor::EHorizontalPlacement::VisibleBounds,
		true, 0.95f, 300.0f, 120.0f, -20.0f, 0.0f, 600.0f);
	EXPECT_FLOAT_EQ(Saved.m_Position, 500.0f);
	EXPECT_FLOAT_EQ(Saved.m_Width, 120.0f);
	EXPECT_FLOAT_EQ(Saved.m_Offset, -20.0f);
	const auto Default = QmHudEditor::ResolveHorizontalPlacement(QmHudEditor::EHorizontalPlacement::VisibleBounds,
		false, 0.0f, -5.0f, 120.0f, -20.0f, 0.0f, 600.0f, 10.0f, 10.0f);
	EXPECT_FLOAT_EQ(Default.m_Position, 30.0f);
}

TEST(QmHudVerticalPlacement, SavedPositionAboveTheLowerBoundIsPushedDown)
{
	const float LowerBound = 40.0f;
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(12.0f, LowerBound, 10.0f, 0.0f, 300.0f), LowerBound);
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(LowerBound, LowerBound, 10.0f, 0.0f, 300.0f), LowerBound);
}

TEST(QmHudVerticalPlacement, SavedPositionBelowTheLowerBoundIsPreserved)
{
	const float LowerBound = 40.0f;
	for(const float SavedY : {40.0f, 60.0f, 180.0f})
	{
		SCOPED_TRACE(SavedY);
		EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(SavedY, LowerBound, 10.0f, 0.0f, 300.0f), SavedY);
	}
}

TEST(QmHudVerticalPlacement, ScreenBottomWinsOverTheLowerBound)
{
	// 下限落在屏幕底边之外时保持元素可见：位置取屏幕允许的最大锚点。
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(20.0f, 290.0f, 30.0f, 0.0f, 300.0f), 270.0f);
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(20.0f, 290.0f, 30.0f, 10.0f, 280.0f, 4.0f), 256.0f);
}

TEST(QmHudVerticalPlacement, DisabledLowerBoundKeepsTheSavedPosition)
{
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(12.0f, QmHudEditor::NO_MINIMUM_ANCHOR_Y, 10.0f, 0.0f, 300.0f), 12.0f);
	EXPECT_FLOAT_EQ(QmHudEditor::ClampAnchorYBelowMinimum(-15.0f, QmHudEditor::NO_MINIMUM_ANCHOR_Y, 10.0f, 0.0f, 300.0f), -15.0f);
}

TEST(QmHudMeasuredGeometry, ReportsLocalContentOffsetAndSizeAfterRendering)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 50.0f, 190.0f, 250.0f};
	// 绘制空间已经放大两倍并平移，可见内容仍须还原到原始外框的局部坐标。
	Geometry.Observe(Transform, Transform, {400.0f, 100.0f, 380.0f, 500.0f}, {410.0f, 520.0f, 370.0f, 70.0f});
	const CUIRect Visible = Geometry.Resolve(Transform, Transform);
	EXPECT_NEAR(Visible.x, 5.0f, 0.001f);
	EXPECT_NEAR(Visible.y, 260.0f, 0.001f);
	EXPECT_NEAR(Visible.w, 185.0f, 0.001f);
	EXPECT_NEAR(Visible.h, 35.0f, 0.001f);
}

TEST(QmHudMeasuredGeometry, KeepsMeasuredContentAtAllFourEdgesAfterMovingAway)
{
	const CUIRect Transform{0.0f, 0.0f, 200.0f, 240.0f};
	for(float Scale : {0.75f, 1.0f, 2.0f})
	{
		SCOPED_TRACE(Scale);
		QmHudEditor::CVisibleBounds Geometry;
		Geometry.Observe(Transform, Transform, {100.0f, 120.0f, 200.0f * Scale, 240.0f * Scale},
			{100.0f + 5.0f * Scale, 120.0f + 180.0f * Scale, 180.0f * Scale, 40.0f * Scale});
		const CUIRect Visible = Geometry.Resolve(Transform, Transform);
		const float aOffsets[] = {Visible.x * Scale, Visible.y * Scale};
		const float aSizes[] = {Visible.w * Scale, Visible.h * Scale};
		for(int Axis = 0; Axis < 2; ++Axis)
		{
			SCOPED_TRACE(Axis);
			const float Offset = aOffsets[Axis];
			const float Size = aSizes[Axis];
			const float Away = QmHudEditor::ResolveAxisSnapEx(250.0f, Size, 20.0f, 1000.0f, nullptr, 0, Offset).m_Position;
			EXPECT_GT(Away + Offset, 20.0f);
			EXPECT_LT(Away + Offset + Size, 1020.0f);
			for(float Position : {-500.0f, 1600.0f})
			{
				SCOPED_TRACE(Position);
				const auto Snapped = QmHudEditor::ResolveAxisSnapEx(Position, Size, 20.0f, 1000.0f, nullptr, 0, Offset);
				ASSERT_TRUE(Snapped.m_HasGuide);
				const float Saved = round_to_int(QmHudEditor::StoreAxisAnchor(Snapped.m_Position, Size, 20.0f, 1000.0f, Offset) * 10000.0f) / 10000.0f;
				const float Restored = QmHudEditor::RestoreAxisAnchor(Saved, Size, 20.0f, 1000.0f, Offset);
				if(Position < 0.0f)
					EXPECT_NEAR(Restored + Offset, 20.0f, 0.001f);
				else
					EXPECT_NEAR(Restored + Offset + Size, 1020.0f, 0.001f);
			}
		}
	}
}

TEST(QmHudMeasuredGeometry, SavesInteriorPositionWhenContentOffsetMovesAnchorOutsideScreen)
{
	for(const float VisibleTop : {100.0f, 210.0f, 210.01f})
	{
		SCOPED_TRACE(VisibleTop);
		const float Offset = 210.0f;
		const float Anchor = VisibleTop - Offset;
		const float Stored = QmHudEditor::StoreAxisAnchor(Anchor, 40.0f, 0.0f, 300.0f, Offset);
		const float Saved = round_to_int(Stored * 10000.0f) / 10000.0f;
		const float Reloaded = QmHudEditor::ClampStoredAxisPosition(Saved);
		const float Restored = QmHudEditor::RestoreAxisAnchor(Reloaded, 40.0f, 0.0f, 300.0f, Offset);
		EXPECT_NEAR(Restored + Offset, VisibleTop, 0.031f);
		EXPECT_NEAR(QmHudEditor::StoreAxisAnchor(Restored, 40.0f, 0.0f, 300.0f, Offset), Saved, 0.0001f);
		// 同一配置在投影到另一分辨率后仍恢复同一比例位置。
		EXPECT_NEAR(QmHudEditor::RestoreAxisAnchor(Reloaded, 80.0f, 20.0f, 600.0f, 420.0f) + 420.0f,
			20.0f + 2.0f * VisibleTop, 0.062f);
	}
}

TEST(QmHudMeasuredGeometry, SavesInteriorPositionWhenContentOffsetMovesAnchorBeyondEnd)
{
	const float Stored = QmHudEditor::StoreAxisAnchor(350.0f, 40.0f, 0.0f, 300.0f, -200.0f);
	const float Saved = round_to_int(Stored * 10000.0f) / 10000.0f;
	EXPECT_FLOAT_EQ(QmHudEditor::RestoreAxisAnchor(Saved, 40.0f, 0.0f, 300.0f, -200.0f), 350.0f);
}

TEST(QmHudMeasuredGeometry, PreservesLegacyPositiveLayoutCoordinates)
{
	EXPECT_FLOAT_EQ(QmHudEditor::RestoreAxisAnchor(0.25f, 40.0f, 20.0f, 300.0f, 10.0f), 95.0f);
	EXPECT_FLOAT_EQ(QmHudEditor::StoreAxisAnchor(95.0f, 40.0f, 20.0f, 300.0f, 10.0f), 0.25f);
}

TEST(QmHudMeasuredGeometry, UsesFreshExplicitBoundsInsteadOfPreviousMeasurement)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 0.0f, 100.0f, 80.0f};
	Geometry.Observe(Transform, Transform, Transform, {4.0f, 10.0f, 60.0f, 20.0f});
	const CUIRect Fresh{6.0f, 12.0f, 70.0f, 30.0f};
	const CUIRect Visible = Geometry.Resolve(Transform, Fresh);
	EXPECT_FLOAT_EQ(Visible.x, Fresh.x);
	EXPECT_FLOAT_EQ(Visible.y, Fresh.y);
	EXPECT_FLOAT_EQ(Visible.w, Fresh.w);
	EXPECT_FLOAT_EQ(Visible.h, Fresh.h);
}

TEST(QmHudMeasuredGeometry, FallsBackAfterTransformSizeChangesOrRuntimeReset)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 0.0f, 100.0f, 80.0f};
	Geometry.Observe(Transform, Transform, Transform, {4.0f, 10.0f, 60.0f, 20.0f});
	const CUIRect Resized{0.0f, 0.0f, 200.0f, 80.0f};
	EXPECT_FLOAT_EQ(Geometry.Resolve(Resized, Resized).w, 200.0f);
	Geometry = {};
	const CUIRect Visible = Geometry.Resolve(Transform, Transform);
	EXPECT_FLOAT_EQ(Visible.x, Transform.x);
	EXPECT_FLOAT_EQ(Visible.y, Transform.y);
	EXPECT_FLOAT_EQ(Visible.w, Transform.w);
	EXPECT_FLOAT_EQ(Visible.h, Transform.h);
}

TEST(QmHudMeasuredGeometry, InvalidMeasurementCannotReplaceUsableBounds)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 0.0f, 100.0f, 80.0f};
	Geometry.BeginRenderFrame();
	Geometry.Observe(Transform, Transform, Transform, {4.0f, 10.0f, 60.0f, 20.0f});
	Geometry.Observe(Transform, Transform, {}, {0.0f, 0.0f, 50.0f, 20.0f});
	Geometry.BeginRenderFrame();
	EXPECT_FLOAT_EQ(Geometry.Resolve(Transform, Transform).w, 60.0f);
}

TEST(QmHudMeasuredGeometry, KeepsChatAnchorAcrossRenderFrames)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 50.0f, 190.0f, 250.0f};
	Geometry.BeginRenderFrame();
	Geometry.Observe(Transform, Transform, Transform, {5.0f, 260.0f, 185.0f, 35.0f});
	for(int Frame = 0; Frame < 4; ++Frame)
	{
		SCOPED_TRACE(Frame);
		Geometry.BeginRenderFrame();
		const CUIRect Visible = Geometry.Resolve(Transform, Transform);
		EXPECT_FLOAT_EQ(Visible.x, 5.0f);
		EXPECT_FLOAT_EQ(Visible.y, 260.0f);
		EXPECT_FLOAT_EQ(Visible.w, 185.0f);
		EXPECT_FLOAT_EQ(Visible.h, 35.0f);
		EXPECT_NEAR(QmHudEditor::RestoreAxisAnchor(0.0f, Visible.w * 1.05f, 0.0f, 533.0f, Visible.x * 1.05f), -5.25f, 0.001f);
		Geometry.Observe(Transform, Transform, Transform, Visible);
	}
}

TEST(QmHudMeasuredGeometry, FallsBackAfterARenderFrameWithoutAValidReport)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 50.0f, 190.0f, 250.0f};
	Geometry.BeginRenderFrame();
	Geometry.Observe(Transform, Transform, Transform, {5.0f, 260.0f, 185.0f, 35.0f});
	Geometry.BeginRenderFrame();
	EXPECT_FLOAT_EQ(Geometry.Resolve(Transform, Transform).x, 5.0f);
	// 无效报告不能让隐藏内容的旧测量继续存活。
	Geometry.Observe(Transform, Transform, {}, {5.0f, 260.0f, 185.0f, 35.0f});
	Geometry.BeginRenderFrame();
	const CUIRect Visible = Geometry.Resolve(Transform, Transform);
	EXPECT_FLOAT_EQ(Visible.x, Transform.x);
	EXPECT_FLOAT_EQ(Visible.y, Transform.y);
	EXPECT_FLOAT_EQ(Visible.w, Transform.w);
	EXPECT_FLOAT_EQ(Visible.h, Transform.h);
}

TEST(QmHudMeasuredGeometry, UsesFreshBoundsAfterReturningFromAHiddenFrame)
{
	QmHudEditor::CVisibleBounds Geometry;
	const CUIRect Transform{0.0f, 50.0f, 190.0f, 250.0f};
	Geometry.BeginRenderFrame();
	Geometry.Observe(Transform, Transform, Transform, {5.0f, 260.0f, 185.0f, 35.0f});
	Geometry.BeginRenderFrame();
	Geometry.BeginRenderFrame();
	EXPECT_FLOAT_EQ(Geometry.Resolve(Transform, Transform).h, 250.0f);
	Geometry.Observe(Transform, Transform, Transform, {5.0f, 230.0f, 185.0f, 65.0f});
	Geometry.BeginRenderFrame();
	const CUIRect Visible = Geometry.Resolve(Transform, Transform);
	EXPECT_FLOAT_EQ(Visible.x, 5.0f);
	EXPECT_FLOAT_EQ(Visible.y, 230.0f);
	EXPECT_FLOAT_EQ(Visible.w, 185.0f);
	EXPECT_FLOAT_EQ(Visible.h, 65.0f);
}

namespace
{
	struct SIntSnapshot
	{
		int m_Value = 0;

		bool operator==(const SIntSnapshot &Other) const { return m_Value == Other.m_Value; }
	};
}

TEST(QmHudEditorHistory, UndoAndRedoRestorePreviousSnapshots)
{
	QmHudEditor::CUndoHistory<SIntSnapshot, 8> History;
	History.Record({0}, {1});
	History.Record({1}, {2});

	SIntSnapshot Restored;
	ASSERT_TRUE(History.Undo({2}, Restored));
	EXPECT_EQ(Restored.m_Value, 1);
	ASSERT_TRUE(History.Undo({1}, Restored));
	EXPECT_EQ(Restored.m_Value, 0);
	EXPECT_FALSE(History.CanUndo());

	ASSERT_TRUE(History.Redo({0}, Restored));
	EXPECT_EQ(Restored.m_Value, 1);
	ASSERT_TRUE(History.Redo({1}, Restored));
	EXPECT_EQ(Restored.m_Value, 2);
	EXPECT_FALSE(History.CanRedo());
}

TEST(QmHudEditorHistory, UnchangedStateDoesNotCreateHistory)
{
	QmHudEditor::CUndoHistory<SIntSnapshot, 8> History;
	History.Record({5}, {5});
	EXPECT_FALSE(History.CanUndo());
	EXPECT_FALSE(History.CanRedo());
}

TEST(QmHudEditorHistory, NewChangeClearsRedoBranch)
{
	QmHudEditor::CUndoHistory<SIntSnapshot, 8> History;
	History.Record({0}, {1});

	SIntSnapshot Restored;
	ASSERT_TRUE(History.Undo({1}, Restored));
	ASSERT_TRUE(History.CanRedo());

	History.Record({0}, {2});
	EXPECT_FALSE(History.CanRedo());
	ASSERT_TRUE(History.Undo({2}, Restored));
	EXPECT_EQ(Restored.m_Value, 0);
}

TEST(QmHudEditorHistory, OldestEntryIsDroppedWhenLimitIsReached)
{
	QmHudEditor::CUndoHistory<SIntSnapshot, 3> History;
	History.Record({0}, {1});
	History.Record({1}, {2});
	History.Record({2}, {3});
	History.Record({3}, {4});

	SIntSnapshot Restored;
	ASSERT_TRUE(History.Undo({4}, Restored));
	EXPECT_EQ(Restored.m_Value, 3);
	ASSERT_TRUE(History.Undo({3}, Restored));
	EXPECT_EQ(Restored.m_Value, 2);
	ASSERT_TRUE(History.Undo({2}, Restored));
	EXPECT_EQ(Restored.m_Value, 1);
	EXPECT_FALSE(History.CanUndo());
}

TEST(QmHudEditorHistory, ClearDropsBothStacks)
{
	QmHudEditor::CUndoHistory<SIntSnapshot, 8> History;
	History.Record({0}, {1});

	SIntSnapshot Restored;
	ASSERT_TRUE(History.Undo({1}, Restored));
	ASSERT_TRUE(History.CanRedo());

	History.Clear();
	EXPECT_FALSE(History.CanUndo());
	EXPECT_FALSE(History.CanRedo());
}
