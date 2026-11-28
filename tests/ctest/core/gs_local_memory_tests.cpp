// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "GS/GSLocalMemory.h"

#include <gtest/gtest.h>

#include <array>

namespace
{
	class GSLocalMemoryTest : public testing::Test
	{
	protected:
		GSLocalMemory m_memory;
		GIFRegBITBLTBUF m_blit = {};
		GIFRegTRXPOS m_pos = {};
		GIFRegTRXREG m_reg = {};
		int m_x = 0;
		int m_y = 0;

		void SetTransfer(int x, int y, int width, int height)
		{
			m_blit.DBW = 2;
			m_blit.DPSM = PSMT4;
			m_pos.DSAX = x;
			m_pos.DSAY = y;
			m_reg.RRW = width;
			m_reg.RRH = height;
			m_x = x;
			m_y = y;
		}

		void Upload(const u8* data, int length)
		{
			GSLocalMemory::m_psm[PSMT4].wi(m_memory, m_x, m_y, data, length, m_blit, m_pos, m_reg);
		}

		u32 Pixel(int x, int y) const
		{
			return m_memory.ReadPixel4(x, y, m_blit.DBP, m_blit.DBW);
		}
	};
} // namespace

TEST_F(GSLocalMemoryTest, OddWidthUploadUsesAbsoluteDestination)
{
	SetTransfer(5, 16, 3, 2);
	const std::array<u8, 3> data = {0x21, 0x43, 0x65};
	Upload(data.data(), data.size());

	EXPECT_EQ(Pixel(5, 16), 1u);
	EXPECT_EQ(Pixel(6, 16), 2u);
	EXPECT_EQ(Pixel(7, 16), 3u);
	EXPECT_EQ(Pixel(5, 17), 4u);
	EXPECT_EQ(Pixel(6, 17), 5u);
	EXPECT_EQ(Pixel(7, 17), 6u);
	EXPECT_EQ(Pixel(4, 16), 0u);
	EXPECT_EQ(Pixel(8, 16), 0u);
	EXPECT_EQ(Pixel(5, 32), 0u);
	EXPECT_EQ(m_x, 5);
	EXPECT_EQ(m_y, 18);
}

TEST_F(GSLocalMemoryTest, OddWidthUploadResumesAcrossByteAndRowBoundaries)
{
	SetTransfer(5, 16, 3, 4);
	const std::array<u8, 6> data = {0x21, 0x43, 0x65, 0x87, 0xa9, 0xcb};
	const std::array<GSVector2i, 6> cursors = {
		GSVector2i(7, 16), GSVector2i(6, 17), GSVector2i(5, 18),
		GSVector2i(7, 18), GSVector2i(6, 19), GSVector2i(5, 20)};
	for (size_t i = 0; i < data.size(); i++)
	{
		SCOPED_TRACE(i);
		Upload(&data[i], 1);
		ASSERT_EQ(m_x, cursors[i].x);
		ASSERT_EQ(m_y, cursors[i].y);
	}

	for (int i = 0; i < 12; i++)
		EXPECT_EQ(Pixel(5 + i % 3, 16 + i / 3), static_cast<u32>(i + 1));
	EXPECT_EQ(Pixel(5, 20), 0u);
}

TEST_F(GSLocalMemoryTest, OddWidthUploadWithNoBytesLeavesCursorAndMemoryUnchanged)
{
	SetTransfer(5, 16, 3, 2);
	const u8 data = 0x21;
	Upload(&data, 0);

	EXPECT_EQ(m_x, 5);
	EXPECT_EQ(m_y, 16);
	EXPECT_EQ(Pixel(5, 16), 0u);
	EXPECT_EQ(Pixel(5, 32), 0u);
}

TEST_F(GSLocalMemoryTest, OddWidthUploadStopsBeforePaddingNibble)
{
	SetTransfer(5, 16, 3, 1);
	const std::array<u8, 2> data = {0x21, 0xf3};
	Upload(data.data(), data.size());

	EXPECT_EQ(Pixel(5, 16), 1u);
	EXPECT_EQ(Pixel(6, 16), 2u);
	EXPECT_EQ(Pixel(7, 16), 3u);
	EXPECT_EQ(Pixel(8, 16), 0u);
	EXPECT_EQ(Pixel(5, 17), 0u);
	EXPECT_EQ(m_x, 5);
	EXPECT_EQ(m_y, 17);
}

TEST_F(GSLocalMemoryTest, SingleColumnUploadSplitsByteAcrossRows)
{
	SetTransfer(0, 0, 1, 2);
	const u8 data = 0xa5;
	Upload(&data, 1);

	EXPECT_EQ(Pixel(0, 0), 5u);
	EXPECT_EQ(Pixel(0, 1), 10u);
	EXPECT_EQ(Pixel(1, 0), 0u);
	EXPECT_EQ(Pixel(0, 2), 0u);
	EXPECT_EQ(m_x, 0);
	EXPECT_EQ(m_y, 2);
}

TEST_F(GSLocalMemoryTest, OddWidthUploadWrapsPixelAddressesWithoutWrappingCursor)
{
	SetTransfer(2047, 2047, 3, 2);
	const std::array<u8, 3> data = {0x21, 0x43, 0x65};
	Upload(data.data(), data.size());

	EXPECT_EQ(Pixel(2047, 2047), 1u);
	EXPECT_EQ(Pixel(0, 2047), 2u);
	EXPECT_EQ(Pixel(1, 2047), 3u);
	EXPECT_EQ(Pixel(2047, 0), 4u);
	EXPECT_EQ(Pixel(0, 0), 5u);
	EXPECT_EQ(Pixel(1, 0), 6u);
	EXPECT_EQ(m_x, 2047);
	EXPECT_EQ(m_y, 2049);
}
