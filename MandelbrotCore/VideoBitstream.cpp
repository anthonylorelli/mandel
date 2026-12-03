#include "VideoBitstream.h"

#include <algorithm>
#include <array>

namespace Mandelbrot::detail
{
    namespace
    {
        struct BitReader
        {
            const uint8_t* data{};
            size_t bits{};
            size_t pos{};
            bool overflow{ false };

            uint32_t ReadBit() noexcept
            {
                if (pos >= bits)
                {
                    overflow = true;
                    return 0;
                }
                const uint32_t b = (data[pos >> 3] >> (7 - (pos & 7))) & 1u;
                ++pos;
                return b;
            }

            uint32_t ReadBits(int n) noexcept
            {
                if (n <= 0) return 0;
                if (n > 32)
                {
                    overflow = true;
                    return 0;
                }
                uint32_t v = 0;
                for (int i = 0; i < n; ++i) v = (v << 1) | ReadBit();
                return v;
            }

            uint32_t ReadUE() noexcept
            {
                int zeros = 0;
                while (zeros < 31)
                {
                    if (pos >= bits)
                    {
                        overflow = true;
                        return 0;
                    }
                    if (ReadBit() != 0) break;
                    ++zeros;
                }
                if (zeros >= 31)
                {
                    overflow = true;
                    return 0;
                }
                return zeros == 0 ? 0 : ((1u << zeros) - 1u + ReadBits(zeros));
            }

            int32_t ReadSE() noexcept
            {
                const uint32_t code = ReadUE();
                return (code & 1u)
                    ? static_cast<int32_t>((code + 1u) >> 1)
                    : -static_cast<int32_t>(code >> 1);
            }
        };

        struct BitWriter
        {
            std::vector<uint8_t> bytes;
            int bitPos{};

            void WriteBit(uint32_t b)
            {
                if (bitPos == 0) bytes.push_back(0);
                if (b & 1u) bytes.back() |= static_cast<uint8_t>(1u << (7 - bitPos));
                bitPos = (bitPos + 1) & 7;
            }

            void WriteBits(uint32_t v, int n)
            {
                for (int i = n - 1; i >= 0; --i) WriteBit((v >> i) & 1u);
            }

            void WriteUE(uint32_t v)
            {
                const uint64_t code = static_cast<uint64_t>(v) + 1ull;
                int len = 0;
                for (uint64_t t = code; t > 1; t >>= 1) ++len;
                for (int i = 0; i < len; ++i) WriteBit(0);
                for (int i = len; i >= 0; --i) WriteBit(static_cast<uint32_t>((code >> i) & 1ull));
            }

            void WriteSE(int32_t v)
            {
                const uint32_t code = v <= 0
                    ? static_cast<uint32_t>(-2 * static_cast<int64_t>(v))
                    : static_cast<uint32_t>(2 * static_cast<int64_t>(v) - 1);
                WriteUE(code);
            }

            void WriteTrailingBits()
            {
                WriteBit(1);
                while (bitPos != 0) WriteBit(0);
            }
        };
        bool CopyH264HrdParameters(BitReader& r, BitWriter& w)
        {
            const uint32_t cpbCntMinus1 = r.ReadUE();
            if (r.overflow || cpbCntMinus1 > 31u) return false;
            w.WriteUE(cpbCntMinus1);
            w.WriteBits(r.ReadBits(4), 4); // bit_rate_scale
            w.WriteBits(r.ReadBits(4), 4); // cpb_size_scale
            for (uint32_t i = 0; i <= cpbCntMinus1; ++i)
            {
                w.WriteUE(r.ReadUE()); // bit_rate_value_minus1[i]
                w.WriteUE(r.ReadUE()); // cpb_size_value_minus1[i]
                w.WriteBit(r.ReadBit()); // cbr_flag[i]
            }
            w.WriteBits(r.ReadBits(5), 5); // initial_cpb_removal_delay_length_minus1
            w.WriteBits(r.ReadBits(5), 5); // cpb_removal_delay_length_minus1
            w.WriteBits(r.ReadBits(5), 5); // dpb_output_delay_length_minus1
            w.WriteBits(r.ReadBits(5), 5); // time_offset_length
            return !r.overflow;
        }

        bool CopyHevcScalingListData(BitReader& r, BitWriter& w)
        {
            for (int sizeId = 0; sizeId < 4; ++sizeId)
            {
                const int step = (sizeId == 3) ? 3 : 1;
                for (int matrixId = 0; matrixId < 6; matrixId += step)
                {
                    const uint32_t predMode = r.ReadBit();
                    w.WriteBit(predMode);
                    if (!predMode)
                    {
                        w.WriteUE(r.ReadUE()); // scaling_list_pred_matrix_id_delta
                    }
                    else
                    {
                        const int coefNum = std::min(64, 1 << (4 + (sizeId << 1)));
                        if (sizeId > 1) w.WriteSE(r.ReadSE()); // scaling_list_dc_coef_minus8
                        for (int i = 0; i < coefNum; ++i) w.WriteSE(r.ReadSE()); // scaling_list_delta_coef
                    }
                    if (r.overflow) return false;
                }
            }
            return true;
        }

        bool CopyHevcSubLayerHrd(BitReader& r, BitWriter& w, uint32_t cpbCntMinus1, bool subPicHrd)
        {
            for (uint32_t i = 0; i <= cpbCntMinus1; ++i)
            {
                w.WriteUE(r.ReadUE()); // bit_rate_value_minus1
                w.WriteUE(r.ReadUE()); // cpb_size_value_minus1
                if (subPicHrd)
                {
                    w.WriteUE(r.ReadUE()); // cpb_size_du_value_minus1
                    w.WriteUE(r.ReadUE()); // bit_rate_du_value_minus1
                }
                w.WriteBit(r.ReadBit()); // cbr_flag
                if (r.overflow) return false;
            }
            return true;
        }

        bool CopyHevcHrdParameters(BitReader& r, BitWriter& w, uint32_t maxSubLayersMinus1)
        {
            const uint32_t nalHrd = r.ReadBit();
            const uint32_t vclHrd = r.ReadBit();
            w.WriteBit(nalHrd);
            w.WriteBit(vclHrd);
            uint32_t subPicHrd = 0;
            if (nalHrd || vclHrd)
            {
                subPicHrd = r.ReadBit();
                w.WriteBit(subPicHrd);
                if (subPicHrd)
                {
                    w.WriteBits(r.ReadBits(8), 8); // tick_divisor_minus2
                    w.WriteBits(r.ReadBits(5), 5); // du_cpb_removal_delay_increment_length_minus1
                    w.WriteBit(r.ReadBit());       // sub_pic_cpb_params_in_pic_timing_sei_flag
                    w.WriteBits(r.ReadBits(5), 5); // dpb_output_delay_du_length_minus1
                }
                w.WriteBits(r.ReadBits(4), 4); // bit_rate_scale
                w.WriteBits(r.ReadBits(4), 4); // cpb_size_scale
                if (subPicHrd) w.WriteBits(r.ReadBits(4), 4); // cpb_size_du_scale
                w.WriteBits(r.ReadBits(5), 5); // initial_cpb_removal_delay_length_minus1
                w.WriteBits(r.ReadBits(5), 5); // au_cpb_removal_delay_length_minus1
                w.WriteBits(r.ReadBits(5), 5); // dpb_output_delay_length_minus1
            }
            if (r.overflow) return false;
            for (uint32_t i = 0; i <= maxSubLayersMinus1; ++i)
            {
                const uint32_t fixedPicRateGeneral = r.ReadBit();
                w.WriteBit(fixedPicRateGeneral);
                uint32_t fixedPicRateWithinCvs = fixedPicRateGeneral;
                if (!fixedPicRateGeneral)
                {
                    fixedPicRateWithinCvs = r.ReadBit();
                    w.WriteBit(fixedPicRateWithinCvs);
                }
                uint32_t lowDelayHrd = 0;
                if (fixedPicRateWithinCvs)
                {
                    w.WriteUE(r.ReadUE()); // elemental_duration_in_tc_minus1
                }
                else
                {
                    lowDelayHrd = r.ReadBit();
                    w.WriteBit(lowDelayHrd);
                }
                uint32_t cpbCntMinus1 = 0;
                if (!lowDelayHrd)
                {
                    cpbCntMinus1 = r.ReadUE();
                    if (r.overflow || cpbCntMinus1 > 31u) return false;
                    w.WriteUE(cpbCntMinus1);
                }
                if (nalHrd && !CopyHevcSubLayerHrd(r, w, cpbCntMinus1, subPicHrd != 0)) return false;
                if (vclHrd && !CopyHevcSubLayerHrd(r, w, cpbCntMinus1, subPicHrd != 0)) return false;
                if (r.overflow) return false;
            }
            return true;
        }

        // Returns the bit index (relative to data) of the final RBSP stop bit ('1'),
        // or SIZE_MAX if no set bit exists.
        size_t FindRbspStopBitPos(const uint8_t* data, size_t byteCount) noexcept
        {
            for (size_t byteIdx = byteCount; byteIdx > 0; --byteIdx)
            {
                const uint8_t b = data[byteIdx - 1];
                if (b == 0) continue;
                for (int bitFromLsb = 0; bitFromLsb < 8; ++bitFromLsb)
                {
                    if ((b & (1u << bitFromLsb)) != 0)
                    {
                        return (byteIdx - 1) * 8u + static_cast<size_t>(7 - bitFromLsb);
                    }
                }
            }
            return static_cast<size_t>(-1);
        }
    }

    std::vector<uint8_t> UnescapeRbsp(const uint8_t* nal, size_t len)
    {
        std::vector<uint8_t> out;
        out.reserve(len);
        for (size_t i = 0; i < len; ++i)
        {
            if (i >= 2 && nal[i] == 0x03 && nal[i - 1] == 0x00 && nal[i - 2] == 0x00)
                continue;
            out.push_back(nal[i]);
        }
        return out;
    }

    std::vector<uint8_t> EscapeRbsp(const std::vector<uint8_t>& rbsp, size_t headerBytes)
    {
        std::vector<uint8_t> out;
        out.reserve(rbsp.size() + 8);
        for (size_t i = 0; i < headerBytes && i < rbsp.size(); ++i)
            out.push_back(rbsp[i]);
        int zeros = 0;
        for (size_t i = headerBytes; i < rbsp.size(); ++i)
        {
            const uint8_t b = rbsp[i];
            if (zeros >= 2 && b <= 0x03)
            {
                out.push_back(0x03);
                zeros = 0;
            }
            out.push_back(b);
            zeros = (b == 0x00) ? (zeros + 1) : 0;
        }
        return out;
    }

    std::vector<uint8_t> PatchH264Sps(const uint8_t* nal, size_t len, int targetW, int targetH)
    {
        auto fallback = [&]() { return std::vector<uint8_t>(nal, nal + len); };
        const auto rbsp = UnescapeRbsp(nal, len);
        if (rbsp.size() < 4) return fallback();

        BitReader r{rbsp.data() + 1, (rbsp.size() - 1) * 8, 0};
        BitWriter w;
        w.WriteBits(rbsp[0], 8);

        const uint32_t profileIdc = r.ReadBits(8);
        const uint32_t constraints = r.ReadBits(8);
        const uint32_t levelIdc = r.ReadBits(8);
        const uint32_t spsId = r.ReadUE();
        w.WriteBits(profileIdc, 8);
        w.WriteBits(constraints, 8);
        w.WriteBits(levelIdc, 8);
        w.WriteUE(spsId);

        uint32_t chromaFormatIdc = 1;
        uint32_t separateColourPlaneFlag = 0;
        if (profileIdc == 100 || profileIdc == 110 || profileIdc == 122 || profileIdc == 244 ||
            profileIdc == 44  || profileIdc == 83  || profileIdc == 86  || profileIdc == 118 ||
            profileIdc == 128 || profileIdc == 134 || profileIdc == 135 || profileIdc == 138 ||
            profileIdc == 139)
        {
            chromaFormatIdc = r.ReadUE();
            if (r.overflow || chromaFormatIdc > 3u) return fallback();
            w.WriteUE(chromaFormatIdc);
            if (chromaFormatIdc == 3)
            {
                separateColourPlaneFlag = r.ReadBit();
                w.WriteBit(separateColourPlaneFlag);
            }
            w.WriteUE(r.ReadUE()); // bit_depth_luma_minus8
            w.WriteUE(r.ReadUE()); // bit_depth_chroma_minus8
            w.WriteBit(r.ReadBit()); // qpprime_y_zero_transform_bypass_flag
            const uint32_t scalingPresent = r.ReadBit();
            w.WriteBit(scalingPresent);
            if (scalingPresent)
            {
                const int count = (chromaFormatIdc != 3) ? 8 : 12;
                for (int i = 0; i < count; ++i)
                {
                    const uint32_t listPresent = r.ReadBit();
                    w.WriteBit(listPresent);
                    if (listPresent)
                    {
                        const int listSize = (i < 6) ? 16 : 64;
                        int lastScale = 8, nextScale = 8;
                        for (int j = 0; j < listSize; ++j)
                        {
                            if (nextScale != 0)
                            {
                                const int32_t delta = r.ReadSE();
                                if (r.overflow) return fallback();
                                w.WriteSE(delta);
                                nextScale = static_cast<int>((static_cast<uint32_t>(lastScale) + static_cast<uint32_t>(delta)) & 255u);
                            }
                            lastScale = (nextScale == 0) ? lastScale : nextScale;
                        }
                    }
                }
            }
        }

        w.WriteUE(r.ReadUE()); // log2_max_frame_num_minus4
        const uint32_t pocType = r.ReadUE();
        w.WriteUE(pocType);
        if (pocType == 0)
        {
            w.WriteUE(r.ReadUE());
        }
        else if (pocType == 1)
        {
            w.WriteBit(r.ReadBit());
            w.WriteSE(r.ReadSE());
            w.WriteSE(r.ReadSE());
            const uint32_t n = r.ReadUE();
            if (r.overflow || n > 255u) return fallback();
            w.WriteUE(n);
            for (uint32_t i = 0; i < n; ++i) w.WriteSE(r.ReadSE());
        }

        w.WriteUE(r.ReadUE()); // max_num_ref_frames
        w.WriteBit(r.ReadBit()); // gaps_in_frame_num_value_allowed_flag
        const uint32_t picWidthMbsMinus1 = r.ReadUE();
        const uint32_t picHeightMapUnitsMinus1 = r.ReadUE();
        const uint32_t frameMbsOnly = r.ReadBit();
        if (r.overflow || picWidthMbsMinus1 > 4095u || picHeightMapUnitsMinus1 > 4095u) return fallback();
        w.WriteUE(picWidthMbsMinus1);
        w.WriteUE(picHeightMapUnitsMinus1);
        w.WriteBit(frameMbsOnly);
        if (!frameMbsOnly) w.WriteBit(r.ReadBit());
        w.WriteBit(r.ReadBit()); // direct_8x8_inference_flag

        if (r.ReadBit()) { r.ReadUE(); r.ReadUE(); r.ReadUE(); r.ReadUE(); }
        if (r.overflow) return fallback();

        const int mbW = static_cast<int>(picWidthMbsMinus1 + 1) * 16;
        const int mbH = static_cast<int>(picHeightMapUnitsMinus1 + 1) * (frameMbsOnly ? 16 : 32);
        const uint32_t chromaArrayType = (separateColourPlaneFlag == 0) ? chromaFormatIdc : 0u;
        const int subWidthC = (chromaArrayType == 1 || chromaArrayType == 2) ? 2 : 1;
        const int subHeightC = (chromaArrayType == 1) ? 2 : 1;
        const int cropUnitX = (chromaArrayType == 0) ? 1 : subWidthC;
        const int cropUnitY = (chromaArrayType == 0)
            ? static_cast<int>(2u - frameMbsOnly)
            : (subHeightC * static_cast<int>(2u - frameMbsOnly));

        const int diffW = mbW - targetW;
        const int diffH = mbH - targetH;
        if (targetW <= 0 || targetH <= 0 || diffW < 0 || diffH < 0 ||
            (diffW % cropUnitX) != 0 || (diffH % cropUnitY) != 0)
        {
            return fallback();
        }
        const int cropRightUnits = diffW / cropUnitX;
        const int cropBottomUnits = diffH / cropUnitY;

        if (cropRightUnits > 0 || cropBottomUnits > 0)
        {
            w.WriteBit(1);
            w.WriteUE(0);
            w.WriteUE(static_cast<uint32_t>(cropRightUnits));
            w.WriteUE(0);
            w.WriteUE(static_cast<uint32_t>(cropBottomUnits));
        }
        else
        {
            w.WriteBit(0);
        }

        // Preserve original VUI timing/HRD/pic_struct/bitstream_restriction while enforcing
        // 1:1 SAR and full-range BT.709 / sRGB color signaling matching our NV12 conversion.
        const uint32_t inVuiPresent = r.ReadBit();
        if (r.overflow) return fallback();

        w.WriteBit(1); // vui_parameters_present_flag

        if (inVuiPresent && r.ReadBit()) // skip input aspect_ratio_info
        {
            const uint32_t idc = r.ReadBits(8);
            if (idc == 255u) { r.ReadBits(16); r.ReadBits(16); }
        }
        w.WriteBit(1);     // aspect_ratio_info_present_flag
        w.WriteBits(1, 8); // aspect_ratio_idc = 1:1

        if (inVuiPresent)
        {
            const uint32_t overscanPresent = r.ReadBit();
            w.WriteBit(overscanPresent);
            if (overscanPresent) w.WriteBit(r.ReadBit());
        }
        else
        {
            w.WriteBit(0); // overscan_info_present_flag
        }

        if (inVuiPresent && r.ReadBit()) // skip input video_signal_type
        {
            r.ReadBits(3); // video_format
            r.ReadBit();   // video_full_range_flag
            if (r.ReadBit()) // colour_description_present_flag
            {
                r.ReadBits(8);
                r.ReadBits(8);
                r.ReadBits(8);
            }
        }
        w.WriteBit(1);      // video_signal_type_present_flag
        w.WriteBits(5, 3);  // video_format = unspecified
        w.WriteBit(1);      // video_full_range_flag = 1 (0..255)
        w.WriteBit(1);      // colour_description_present_flag
        w.WriteBits(1, 8);  // colour_primaries = BT.709
        w.WriteBits(13, 8); // transfer_characteristics = sRGB
        w.WriteBits(1, 8);  // matrix_coefficients = BT.709

        if (inVuiPresent)
        {
            const uint32_t chromaLocPresent = r.ReadBit();
            w.WriteBit(chromaLocPresent);
            if (chromaLocPresent)
            {
                w.WriteUE(r.ReadUE());
                w.WriteUE(r.ReadUE());
            }

            const uint32_t timingPresent = r.ReadBit();
            w.WriteBit(timingPresent);
            if (timingPresent)
            {
                w.WriteBits(r.ReadBits(32), 32); // num_units_in_tick
                w.WriteBits(r.ReadBits(32), 32); // time_scale
                w.WriteBit(r.ReadBit());         // fixed_frame_rate_flag
            }

            const uint32_t nalHrdPresent = r.ReadBit();
            w.WriteBit(nalHrdPresent);
            if (nalHrdPresent && !CopyH264HrdParameters(r, w)) return fallback();

            const uint32_t vclHrdPresent = r.ReadBit();
            w.WriteBit(vclHrdPresent);
            if (vclHrdPresent && !CopyH264HrdParameters(r, w)) return fallback();

            if (nalHrdPresent || vclHrdPresent) w.WriteBit(r.ReadBit()); // low_delay_hrd_flag

            w.WriteBit(r.ReadBit()); // pic_struct_present_flag

            const uint32_t restrictionPresent = r.ReadBit();
            w.WriteBit(restrictionPresent);
            if (restrictionPresent)
            {
                w.WriteBit(r.ReadBit()); // motion_vectors_over_pic_boundaries_flag
                w.WriteUE(r.ReadUE());   // max_bytes_per_pic_denom
                w.WriteUE(r.ReadUE());   // max_bits_per_mb_denom
                w.WriteUE(r.ReadUE());   // log2_max_mv_length_horizontal
                w.WriteUE(r.ReadUE());   // log2_max_mv_length_vertical
                w.WriteUE(r.ReadUE());   // max_num_reorder_frames
                w.WriteUE(r.ReadUE());   // max_dec_frame_buffering
            }
            if (r.overflow) return fallback();
        }
        else
        {
            w.WriteBit(0); // chroma_loc_info_present_flag
            w.WriteBit(0); // timing_info_present_flag
            w.WriteBit(0); // nal_hrd_parameters_present_flag
            w.WriteBit(0); // vcl_hrd_parameters_present_flag
            w.WriteBit(0); // pic_struct_present_flag
            w.WriteBit(0); // bitstream_restriction_flag
        }

        w.WriteTrailingBits();
        return EscapeRbsp(w.bytes, 1);
    }

    std::vector<uint8_t> PatchHevcSps(const uint8_t* nal, size_t len, int targetW, int targetH)
    {
        auto fallback = [&]() { return std::vector<uint8_t>(nal, nal + len); };
        const auto rbsp = UnescapeRbsp(nal, len);
        if (rbsp.size() < 16) return fallback();

        const size_t rbspStopBitPos = FindRbspStopBitPos(rbsp.data() + 2, rbsp.size() - 2);
        if (rbspStopBitPos == static_cast<size_t>(-1)) return fallback();

        BitReader r{rbsp.data() + 2, (rbsp.size() - 2) * 8, 0};
        BitWriter w;
        w.WriteBits(rbsp[0], 8);
        w.WriteBits(rbsp[1], 8);

        const uint32_t vpsId = r.ReadBits(4);
        const uint32_t maxSubLayersMinus1 = r.ReadBits(3);
        const uint32_t temporalIdNesting = r.ReadBit();
        if (r.overflow || maxSubLayersMinus1 > 6u) return fallback();
        w.WriteBits(vpsId, 4);
        w.WriteBits(maxSubLayersMinus1, 3);
        w.WriteBit(temporalIdNesting);

        for (int i = 0; i < 12; ++i) w.WriteBits(r.ReadBits(8), 8);
        std::array<uint32_t, 8> subProf{}, subLvl{};
        for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
        {
            subProf[i] = r.ReadBit();
            subLvl[i] = r.ReadBit();
            w.WriteBit(subProf[i]);
            w.WriteBit(subLvl[i]);
        }
        if (maxSubLayersMinus1 > 0)
        {
            for (uint32_t i = maxSubLayersMinus1; i < 8; ++i) w.WriteBits(r.ReadBits(2), 2);
        }
        for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
        {
            if (subProf[i]) for (int b = 0; b < 11; ++b) w.WriteBits(r.ReadBits(8), 8);
            if (subLvl[i]) w.WriteBits(r.ReadBits(8), 8);
        }

        w.WriteUE(r.ReadUE()); // sps_seq_parameter_set_id
        const uint32_t chromaFormatIdc = r.ReadUE();
        if (r.overflow || chromaFormatIdc > 3u) return fallback();
        w.WriteUE(chromaFormatIdc);
        uint32_t separateColourPlaneFlag = 0;
        if (chromaFormatIdc == 3)
        {
            separateColourPlaneFlag = r.ReadBit();
            w.WriteBit(separateColourPlaneFlag);
        }
        const uint32_t picW = r.ReadUE();
        const uint32_t picH = r.ReadUE();
        if (r.overflow || picW > 65536u || picH > 65536u) return fallback();
        w.WriteUE(picW);
        w.WriteUE(picH);

        if (r.ReadBit()) { r.ReadUE(); r.ReadUE(); r.ReadUE(); r.ReadUE(); }
        if (r.overflow) return fallback();

        const int subWidthC = ((chromaFormatIdc == 1 || chromaFormatIdc == 2) && !separateColourPlaneFlag) ? 2 : 1;
        const int subHeightC = (chromaFormatIdc == 1 && !separateColourPlaneFlag) ? 2 : 1;
        const int diffW = static_cast<int>(picW) - targetW;
        const int diffH = static_cast<int>(picH) - targetH;
        if (targetW <= 0 || targetH <= 0 || diffW < 0 || diffH < 0 ||
            (diffW % subWidthC) != 0 || (diffH % subHeightC) != 0)
        {
            return fallback();
        }
        const int cropRightUnits = diffW / subWidthC;
        const int cropBottomUnits = diffH / subHeightC;
        if (cropRightUnits > 0 || cropBottomUnits > 0)
        {
            w.WriteBit(1);
            w.WriteUE(0);
            w.WriteUE(static_cast<uint32_t>(cropRightUnits));
            w.WriteUE(0);
            w.WriteUE(static_cast<uint32_t>(cropBottomUnits));
        }
        else
        {
            w.WriteBit(0);
        }

        w.WriteUE(r.ReadUE()); // bit_depth_luma_minus8
        w.WriteUE(r.ReadUE()); // bit_depth_chroma_minus8
        const uint32_t log2MaxPocMinus4 = r.ReadUE();
        if (r.overflow || log2MaxPocMinus4 > 12u) return fallback();
        w.WriteUE(log2MaxPocMinus4);
        const uint32_t subLayerOrdering = r.ReadBit();
        w.WriteBit(subLayerOrdering);
        for (uint32_t i = (subLayerOrdering ? 0u : maxSubLayersMinus1); i <= maxSubLayersMinus1; ++i)
        {
            w.WriteUE(r.ReadUE());
            w.WriteUE(r.ReadUE());
            w.WriteUE(r.ReadUE());
        }
        w.WriteUE(r.ReadUE()); // log2_min_luma_coding_block_size_minus3
        w.WriteUE(r.ReadUE()); // log2_diff_max_min_luma_coding_block_size
        w.WriteUE(r.ReadUE()); // log2_min_luma_transform_block_size_minus2
        w.WriteUE(r.ReadUE()); // log2_diff_max_min_luma_transform_block_size
        w.WriteUE(r.ReadUE()); // max_transform_hierarchy_depth_inter
        w.WriteUE(r.ReadUE()); // max_transform_hierarchy_depth_intra
        const uint32_t scalingListEnabled = r.ReadBit();
        w.WriteBit(scalingListEnabled);
        if (scalingListEnabled)
        {
            const uint32_t scalingData = r.ReadBit();
            w.WriteBit(scalingData);
            if (scalingData && !CopyHevcScalingListData(r, w)) return fallback();
        }
        w.WriteBit(r.ReadBit()); // amp_enabled_flag
        w.WriteBit(r.ReadBit()); // sample_adaptive_offset_enabled_flag
        const uint32_t pcmEnabled = r.ReadBit();
        w.WriteBit(pcmEnabled);
        if (pcmEnabled)
        {
            w.WriteBits(r.ReadBits(4), 4);
            w.WriteBits(r.ReadBits(4), 4);
            w.WriteUE(r.ReadUE());
            w.WriteUE(r.ReadUE());
            w.WriteBit(r.ReadBit());
        }
        const uint32_t numStRps = r.ReadUE();
        if (r.overflow || numStRps > 64u) return fallback();
        w.WriteUE(numStRps);
        std::array<uint32_t, 65> numDeltaPocs{};
        for (uint32_t stIdx = 0; stIdx < numStRps; ++stIdx)
        {
            const uint32_t interRps = (stIdx != 0) ? r.ReadBit() : 0;
            if (stIdx != 0) w.WriteBit(interRps);
            if (interRps)
            {
                w.WriteBit(r.ReadBit());
                w.WriteUE(r.ReadUE());
                const uint32_t refIdx = stIdx - 1;
                uint32_t count = 0;
                for (uint32_t j = 0; j <= numDeltaPocs[refIdx]; ++j)
                {
                    const uint32_t used = r.ReadBit();
                    w.WriteBit(used);
                    const uint32_t useDelta = used ? 1u : r.ReadBit();
                    if (!used) w.WriteBit(useDelta);
                    if (used || useDelta) ++count;
                }
                if (r.overflow || count > 16u) return fallback();
                numDeltaPocs[stIdx] = count;
            }
            else
            {
                const uint32_t neg = r.ReadUE();
                const uint32_t pos = r.ReadUE();
                if (r.overflow || neg > 16u || pos > 16u || neg + pos > 16u) return fallback();
                w.WriteUE(neg);
                w.WriteUE(pos);
                numDeltaPocs[stIdx] = neg + pos;
                for (uint32_t j = 0; j < neg; ++j) { w.WriteUE(r.ReadUE()); w.WriteBit(r.ReadBit()); }
                for (uint32_t j = 0; j < pos; ++j) { w.WriteUE(r.ReadUE()); w.WriteBit(r.ReadBit()); }
            }
        }
        const uint32_t ltRpsPresent = r.ReadBit();
        w.WriteBit(ltRpsPresent);
        if (ltRpsPresent)
        {
            const uint32_t numLt = r.ReadUE();
            if (r.overflow || numLt > 32u) return fallback();
            w.WriteUE(numLt);
            const int pocBits = static_cast<int>(log2MaxPocMinus4 + 4u);
            for (uint32_t j = 0; j < numLt; ++j)
            {
                w.WriteBits(r.ReadBits(pocBits), pocBits);
                w.WriteBit(r.ReadBit());
            }
        }
        w.WriteBit(r.ReadBit()); // sps_temporal_mvp_enabled_flag
        w.WriteBit(r.ReadBit()); // strong_intra_smoothing_enabled_flag
        const uint32_t inVuiPresent = r.ReadBit();
        if (r.overflow) return fallback();

        w.WriteBit(1); // vui_parameters_present_flag

        if (inVuiPresent && r.ReadBit()) // skip input aspect_ratio_info
        {
            const uint32_t idc = r.ReadBits(8);
            if (idc == 255u) { r.ReadBits(16); r.ReadBits(16); }
        }
        w.WriteBit(1);     // aspect_ratio_info_present_flag
        w.WriteBits(1, 8); // aspect_ratio_idc = 1:1

        if (inVuiPresent)
        {
            const uint32_t overscanPresent = r.ReadBit();
            w.WriteBit(overscanPresent);
            if (overscanPresent) w.WriteBit(r.ReadBit());
        }
        else
        {
            w.WriteBit(0); // overscan_info_present_flag
        }

        if (inVuiPresent && r.ReadBit()) // skip input video_signal_type
        {
            r.ReadBits(3); // video_format
            r.ReadBit();   // video_full_range_flag
            if (r.ReadBit()) // colour_description_present_flag
            {
                r.ReadBits(8);
                r.ReadBits(8);
                r.ReadBits(8);
            }
        }
        w.WriteBit(1);      // video_signal_type_present_flag
        w.WriteBits(5, 3);  // video_format = unspecified
        w.WriteBit(1);      // video_full_range_flag = 1 (0..255)
        w.WriteBit(1);      // colour_description_present_flag
        w.WriteBits(1, 8);  // colour_primaries = BT.709
        w.WriteBits(13, 8); // transfer_characteristics = sRGB
        w.WriteBits(1, 8);  // matrix_coefficients = BT.709

        if (inVuiPresent)
        {
            const uint32_t chromaLocPresent = r.ReadBit();
            w.WriteBit(chromaLocPresent);
            if (chromaLocPresent)
            {
                w.WriteUE(r.ReadUE());
                w.WriteUE(r.ReadUE());
            }
            w.WriteBit(r.ReadBit()); // neutral_chroma_indication_flag
            w.WriteBit(r.ReadBit()); // field_seq_flag
            w.WriteBit(r.ReadBit()); // frame_field_info_present_flag

            const uint32_t defDispPresent = r.ReadBit();
            w.WriteBit(defDispPresent);
            if (defDispPresent)
            {
                w.WriteUE(r.ReadUE());
                w.WriteUE(r.ReadUE());
                w.WriteUE(r.ReadUE());
                w.WriteUE(r.ReadUE());
            }

            const uint32_t timingPresent = r.ReadBit();
            w.WriteBit(timingPresent);
            if (timingPresent)
            {
                w.WriteBits(r.ReadBits(32), 32); // vui_num_units_in_tick
                w.WriteBits(r.ReadBits(32), 32); // vui_time_scale
                const uint32_t pocProp = r.ReadBit();
                w.WriteBit(pocProp);
                if (pocProp) w.WriteUE(r.ReadUE()); // vui_num_ticks_poc_diff_one_minus1
                const uint32_t hrdPresent = r.ReadBit();
                w.WriteBit(hrdPresent);
                if (hrdPresent && !CopyHevcHrdParameters(r, w, maxSubLayersMinus1)) return fallback();
            }

            const uint32_t restrictionPresent = r.ReadBit();
            w.WriteBit(restrictionPresent);
            if (restrictionPresent)
            {
                w.WriteBit(r.ReadBit()); // tiles_fixed_structure_flag
                w.WriteBit(r.ReadBit()); // motion_vectors_over_pic_boundaries_flag
                w.WriteBit(r.ReadBit()); // restricted_ref_pic_lists_flag
                w.WriteUE(r.ReadUE());   // min_spatial_segmentation_idc
                w.WriteUE(r.ReadUE());   // max_bytes_per_pic_denom
                w.WriteUE(r.ReadUE());   // max_bits_per_min_cu_denom
                w.WriteUE(r.ReadUE());   // log2_max_mv_length_horizontal
                w.WriteUE(r.ReadUE());   // log2_max_mv_length_vertical
            }
            if (r.overflow) return fallback();
        }
        else
        {
            w.WriteBit(0); // chroma_loc_info_present_flag
            w.WriteBit(0); // neutral_chroma_indication_flag
            w.WriteBit(0); // field_seq_flag
            w.WriteBit(0); // frame_field_info_present_flag
            w.WriteBit(0); // default_display_window_flag
            w.WriteBit(0); // vui_timing_info_present_flag
            w.WriteBit(0); // bitstream_restriction_flag
        }

        // Preserve sps_extension_present_flag and any trailing SPS extension RBSP bits verbatim.
        if (r.pos >= rbspStopBitPos) return fallback();
        while (r.pos < rbspStopBitPos)
        {
            w.WriteBit(r.ReadBit());
        }
        if (r.overflow) return fallback();

        w.WriteTrailingBits();
        return EscapeRbsp(w.bytes, 2);
    }

    bool ParseHevcSpsInfo(const uint8_t* nal, size_t len, HevcSpsInfo& out) noexcept
    {
        out = {};
        if (!nal || len < 16) return false;
        const auto rbsp = UnescapeRbsp(nal, len);
        if (rbsp.size() < 16) return false;

        HevcSpsInfo parsed{};
        BitReader r{ rbsp.data() + 2, (rbsp.size() - 2) * 8, 0 };
        (void)r.ReadBits(4); // vps_id
        const uint32_t maxSubLayersMinus1 = r.ReadBits(3);
        const uint32_t temporalIdNesting = r.ReadBit();
        if (r.overflow || maxSubLayersMinus1 > 6u) return false;

        parsed.numTemporalLayers = static_cast<uint8_t>(maxSubLayersMinus1 + 1u);
        parsed.temporalIdNested = static_cast<uint8_t>(temporalIdNesting & 1u);
        for (int i = 0; i < 12; ++i)
        {
            parsed.profileTierLevel[i] = static_cast<uint8_t>(r.ReadBits(8));
        }
        std::array<uint32_t, 8> subProf{}, subLvl{};
        for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
        {
            subProf[i] = r.ReadBit();
            subLvl[i] = r.ReadBit();
        }
        if (maxSubLayersMinus1 > 0)
        {
            for (uint32_t i = maxSubLayersMinus1; i < 8; ++i) (void)r.ReadBits(2);
        }
        for (uint32_t i = 0; i < maxSubLayersMinus1; ++i)
        {
            if (subProf[i]) for (int b = 0; b < 11; ++b) (void)r.ReadBits(8);
            if (subLvl[i]) (void)r.ReadBits(8);
        }

        (void)r.ReadUE(); // sps_seq_parameter_set_id
        const uint32_t chromaFormatIdc = r.ReadUE();
        if (r.overflow || chromaFormatIdc > 3u) return false;
        if (chromaFormatIdc == 3) (void)r.ReadBit(); // separate_colour_plane_flag
        (void)r.ReadUE(); // pic_width_in_luma_samples
        (void)r.ReadUE(); // pic_height_in_luma_samples
        if (r.ReadBit()) { (void)r.ReadUE(); (void)r.ReadUE(); (void)r.ReadUE(); (void)r.ReadUE(); }
        const uint32_t bitDepthLumaMinus8 = r.ReadUE();
        const uint32_t bitDepthChromaMinus8 = r.ReadUE();
        if (r.overflow || bitDepthLumaMinus8 > 6u || bitDepthChromaMinus8 > 6u) return false;

        parsed.chromaFormatIdc = static_cast<uint8_t>(chromaFormatIdc);
        parsed.bitDepthLumaMinus8 = static_cast<uint8_t>(bitDepthLumaMinus8);
        parsed.bitDepthChromaMinus8 = static_cast<uint8_t>(bitDepthChromaMinus8);
        out = parsed;
        return true;
    }

    void SplitAnnexB(
        const uint8_t* data,
        size_t size,
        std::vector<std::pair<const uint8_t*, size_t>>& nalus)
    {
        nalus.clear();
        auto findStart = [&](size_t from, size_t& scLen) noexcept -> size_t
        {
            for (size_t p = from; p + 3 <= size; ++p)
            {
                if (data[p] == 0 && data[p + 1] == 0)
                {
                    if (data[p + 2] == 1) { scLen = 3; return p; }
                    if (p + 4 <= size && data[p + 2] == 0 && data[p + 3] == 1) { scLen = 4; return p; }
                }
            }
            return size;
        };
        size_t scLen = 0;
        size_t pos = findStart(0, scLen);
        while (pos < size)
        {
            const size_t nalStart = pos + scLen;
            size_t nextScLen = 0;
            const size_t nextPos = findStart(nalStart, nextScLen);
            size_t nalEnd = nextPos;
            while (nalEnd > nalStart && data[nalEnd - 1] == 0) --nalEnd;
            if (nalEnd > nalStart) nalus.emplace_back(data + nalStart, nalEnd - nalStart);
            pos = nextPos;
            scLen = nextScLen;
        }
    }
}
