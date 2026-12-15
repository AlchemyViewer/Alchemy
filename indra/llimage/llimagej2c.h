/**
 * @file llimagej2c.h
 * @brief Image implmenation for jpeg2000.
 *
 * $LicenseInfo:firstyear=2001&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#ifndef LL_LLIMAGEJ2C_H
#define LL_LLIMAGEJ2C_H

#include "alj2clayout.h"
#include "llimage.h"
#include "llassettype.h"

#include <atomic>

// JPEG2000 : compression rate used in j2c conversion.
const F32 DEFAULT_COMPRESSION_RATE = 1.f/8.f;

class LLImageJ2CImpl;

// What an image to encode holds, which an encoder may code it by: its colour
// transform, how its errors are weighted, how it is resized.
enum class EJ2CContent : U8
{
    Colour, // base colour, emissive, any ordinary image
    Data,   // channels of packed data: metallic and roughness, masks
    Normal, // a normal map
};

class LLImageJ2C : public LLImageFormatted
{
protected:
    virtual ~LLImageJ2C();

public:
    LLImageJ2C();

    // Base class overrides
    /*virtual*/ std::string getExtension() { return std::string("j2c"); }
    /*virtual*/ void deleteData();
    /*virtual*/ bool updateData();
    /*virtual*/ bool decode(LLImageRaw *raw_imagep, F32 decode_time);
    /*virtual*/ bool decodeChannels(LLImageRaw *raw_imagep, F32 decode_time, S32 first_channel, S32 max_channel_count);
    /*virtual*/ bool encode(const LLImageRaw *raw_imagep, F32 encode_time);
    /*virtual*/ S32 calcHeaderSize();
    /*virtual*/ S32 calcDataSize(S32 discard_level = 0);
    /*virtual*/ S32 calcDiscardLevelBytes(S32 bytes);
    /*virtual*/ S8  getRawDiscardLevel();
    // Override these so that we don't try to set a global variable from a DLL
    /*virtual*/ void resetLastError();
    /*virtual*/ void setLastError(const std::string& message, const std::string& filename = std::string());

    bool initDecode(LLImageRaw &raw_image, int discard_level, int* region);
    bool initEncode(LLImageRaw &raw_image, int blocks_size, int precincts_size, int levels);

    // Encode with comment text
    bool encode(const LLImageRaw *raw_imagep, const char* comment_text, F32 encode_time=0.0);

    bool validate(U8 *data, U32 file_size);
    bool loadAndValidate(const std::string &filename);

    // Encode accessors
    void setReversible(const bool reversible); // Use non-lossy?
    void setMaxBytes(S32 max_bytes);
    S32 getMaxBytes() const { return mMaxBytes; }
    void setEncodeContent(EJ2CContent content) { mEncodeContent = content; }
    EJ2CContent getEncodeContent() const { return mEncodeContent; }

    // Scales raw_image in place to new_width by new_height for encoding as
    // this image's content: by the implementation where it resizes by
    // content, else by LLImageRaw::scale.
    bool scaleForEncode(LLImageRaw& raw_image, S32 new_width, S32 new_height);

    static S32 calcHeaderSizeJ2C();
    static S32 calcDataSizeJ2C(S32 w, S32 h, S32 comp, S32 discard_level, F32 rate = DEFAULT_COMPRESSION_RATE);

    // The codestream's layout, read from the data once it holds the main header and the
    // first SOT. calcDataSize() and calcDiscardLevelBytes() follow it whenever it is valid.
    const ALJ2CLayout& getLayout() const { return mLayout; }

    static std::string getEngineInfo();

    // Whether a decode, or an upload's encode, may spread over threads the
    // codec shares between them, where the codec has such threads, rather than
    // run on its caller's thread alone. On until set otherwise; a change
    // applies to the decodes and encodes that start after it.
    static void setCodecThreads(bool spread) { sCodecThreads.store(spread, std::memory_order_relaxed); }
    static bool getCodecThreads() { return sCodecThreads.load(std::memory_order_relaxed); }

protected:
    friend class LLImageJ2CImpl;
    friend class LLImageJ2COJ;
    friend class ALImageJ2CRS;
    void decodeFailed();
    void updateRawDiscardLevel();

    /*virtual*/ void onDataChanged();

    ALJ2CLayout mLayout;

    S32 mMaxBytes; // Maximum number of bytes of data to use...

    S32 mDataSizes[MAX_DISCARD_LEVEL+1];        // Size of data required to reach a given level
    U32 mAreaUsedForDataSizeCalcs;              // Height * width used to calculate mDataSizes

    S8  mRawDiscardLevel;
    F32 mRate;
    bool mReversible;
    EJ2CContent mEncodeContent = EJ2CContent::Colour;
    std::unique_ptr<LLImageJ2CImpl> mImpl;
    std::string mLastError;

    static std::atomic<bool> sCodecThreads;
};

// Derive from this class to implement JPEG2000 decoding
class LLImageJ2CImpl
{
public:
    virtual ~LLImageJ2CImpl();
protected:
    // Find out the image size and number of channels.
    // Return value:
    // true: image size and number of channels was determined
    // false: error on decode
    virtual bool getMetadata(LLImageJ2C &base) = 0;
    // Decode the raw image optionally aborting (to continue later) after
    // decode_time seconds.  Decode at most max_channel_count and start
    // decoding channel first_channel.
    // Return value:
    // true: decoding complete (even if it failed)
    // false: time expired while decoding
    virtual bool decodeImpl(LLImageJ2C &base, LLImageRaw &raw_image, F32 decode_time, S32 first_channel, S32 max_channel_count) = 0;
    virtual bool encodeImpl(LLImageJ2C &base, const LLImageRaw &raw_image, const char* comment_text, F32 encode_time=0.0,
                            bool reversible=false) = 0;
    virtual bool initDecode(LLImageJ2C &base, LLImageRaw &raw_image, int discard_level = -1, int* region = NULL) = 0;
    virtual bool initEncode(LLImageJ2C &base, LLImageRaw &raw_image, int blocks_size = -1, int precincts_size = -1, int levels = 0) = 0;
    // Scales raw_image in place for encoding as base's content. Returns false
    // where the implementation leaves resizing to LLImageRaw.
    virtual bool resizeImpl(LLImageJ2C& base, LLImageRaw& raw_image, S32 new_width, S32 new_height)
    {
        return false;
    }

    virtual std::string getEngineInfo() const = 0;

    friend class LLImageJ2C;
};

#define LINDEN_J2C_COMMENT_PREFIX "LL_" // Used by LLAppearanceUtility

#endif
