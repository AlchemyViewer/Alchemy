/**
* @file   llsnapshotlivepreview.h
* @brief  Header file for llsnapshotlivepreview
* @author Gilbert@lindenlab.com
*
* $LicenseInfo:firstyear=2013&license=viewerlgpl$
* Second Life Viewer Source Code
* Copyright (C) 2013, Linden Research, Inc.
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
#ifndef LL_LLSNAPSHOTLIVEPREVIEW_H
#define LL_LLSNAPSHOTLIVEPREVIEW_H

#include "alsnapshotcutout.h"
#include "llsnapshotmodel.h"
#include "llviewertexture.h"
#include "llviewerwindow.h"

#include <optional>

class LLImageJPEG;

///----------------------------------------------------------------------------
/// Class LLSnapshotLivePreview
///----------------------------------------------------------------------------
class LLSnapshotLivePreview final : public LLView
{
    LOG_CLASS(LLSnapshotLivePreview);
public:
    AL_VIEW_TYPE(LLSnapshotLivePreview, LLView);

    typedef boost::signals2::signal<void(void)> snapshot_saved_signal_t;

    static void saveLocal(LLPointer<LLImageFormatted> image, const snapshot_saved_signal_t::slot_type& success_cb = snapshot_saved_signal_t(), const snapshot_saved_signal_t::slot_type& failure_cb = snapshot_saved_signal_t());
    /// An empty image of @a format, at @a quality where the format has one.
    static LLPointer<LLImageFormatted> createFormattedImage(LLSnapshotModel::ESnapshotFormat format, S32 quality);
    struct Params : public LLInitParam::Block<Params, LLView::Params>
    {
        Params()
        {
            name = "snapshot_live_preview";
            mouse_opaque = false;
        }
    };


    LLSnapshotLivePreview(const LLSnapshotLivePreview::Params& p);
    ~LLSnapshotLivePreview();

    void setContainer(LLView* container) { mViewContainer = container; }

    /*virtual*/ void draw() override;
    /*virtual*/ void reshape(S32 width, S32 height, bool called_from_parent) override;

    void setSize(S32 w, S32 h);
    void setWidth(S32 w) { mWidth[mCurImageIndex] = w; }
    void setHeight(S32 h) { mHeight[mCurImageIndex] = h; }
    void getSize(S32& w, S32& h) const;
    S32 getWidth() const { return mWidth[mCurImageIndex]; }
    S32 getHeight() const { return mHeight[mCurImageIndex]; }
    S32 getEncodedImageWidth() const;
    S32 getEncodedImageHeight() const;
    void estimateDataSize();
    S32 getDataSize() const { return mDataSize; }
    void setMaxImageSize(S32 size) ;
    S32  getMaxImageSize() {return mMaxImageSize ;}

    LLSnapshotModel::ESnapshotType getSnapshotType() const { return mSnapshotType; }
    LLSnapshotModel::ESnapshotFormat getSnapshotFormat() const { return mSnapshotFormat; }
    bool getSnapshotUpToDate() const { return mSnapshotUpToDate; }
    bool isSnapshotActive() { return mSnapshotActive; }
    LLViewerTexture* getThumbnailImage() const { return mThumbnailImage ; }
    S32  getThumbnailWidth() const { return mThumbnailWidth ; }
    S32  getThumbnailHeight() const { return mThumbnailHeight ; }
    bool getThumbnailLock() const { return mThumbnailUpdateLock ; }
    bool getThumbnailUpToDate() const { return mThumbnailUpToDate ;}
    void setThumbnailSubsampled(bool subsampled) { mThumbnailSubsampled = subsampled; }

    LLViewerTexture* getCurrentImage();
    F32 getImageAspect();
    const LLRect& getImageRect() const { return mImageRect[mCurImageIndex]; }
    bool isImageScaled() const { return mImageScaled[mCurImageIndex]; }
    void setImageScaled(bool scaled) { mImageScaled[mCurImageIndex] = scaled; }
    const LLVector3d& getPosTakenGlobal() const { return mPosTakenGlobal; }

    void setSnapshotType(LLSnapshotModel::ESnapshotType type) { mSnapshotType = type; }
    void setSnapshotFormat(LLSnapshotModel::ESnapshotFormat format);
    bool setSnapshotQuality(S32 quality, bool set_by_user = true);
    void setSnapshotBufferType(LLSnapshotModel::ESnapshotLayerType type) { mSnapshotBufferType = type; }
    void setAllowRenderUI(bool allow) { mAllowRenderUI = allow; }
    void setAllowFullScreenPreview(bool allow) { mAllowFullScreenPreview = allow; }
    void setFilter(std::string filter_name) { mFilterName = filter_name; }
    std::string  getFilter() const { return mFilterName; }
    /// The cutout this preview takes, or none. Set by whoever owns the preview
    /// (ALSnapshotCutout::fromSettings), never read from settings here: previews of
    /// other floaters share the list and the settings.
    void setCutout(const std::optional<ALSnapshotCutout>& cutout);
    bool hasCutout() const { return mCutout.has_value(); }
    /// The last cutout drawn was its fill alone: the subject nowhere in view.
    bool cutoutDrewNothing() const { return mCutout.has_value() && !mCutoutDrawn; }
    void updateSnapshot(bool new_snapshot, bool new_thumbnail = false, F32 delay = 0.f);
    void saveTexture(bool outfit_snapshot = false, std::string name = "");
    void saveLocal(const snapshot_saved_signal_t::slot_type& success_cb, const snapshot_saved_signal_t::slot_type& failure_cb);
    /// Puts the image Save would write on the clipboard: its size, format and
    /// quality, and a PNG beside it where the format is another, for the
    /// applications that paste nothing else. False where it could not.
    bool copyToClipboard();

    LLPointer<LLImageFormatted> getFormattedImage();
    LLPointer<LLImageRaw>       getEncodedImage();
    bool createUploadFile(const std::string &out_file, const S32 max_image_dimentions, const S32 min_image_dimentions);

    /// Sets size of preview thumbnail image and the surrounding rect.
    void setThumbnailPlaceholderRect(const LLRect& rect) {mThumbnailPlaceholderRect = rect; }
    bool setThumbnailImageSize() ;
    /// True if the thumbnail is the preview made smaller, rather than a
    /// screen grab of its own -- and so sized from the preview too.
    bool thumbnailScaledFromPreview() const;
    void generateThumbnailImage(bool force_update = false) ;
    void resetThumbnailImage() { mThumbnailImage = NULL ; }
    void drawPreviewRect(S32 offset_x, S32 offset_y, LLColor4 alpha_color = LLColor4(0.5f, 0.5f, 0.5f, 0.8f));
    void prepareFreezeFrame();

    LLViewerTexture* getBigThumbnailImage();
    S32  getBigThumbnailWidth() const { return mBigThumbnailWidth ; }
    S32  getBigThumbnailHeight() const { return mBigThumbnailHeight ; }

    // Returns true when snapshot generated, false otherwise.
    static bool onIdle( void* snapshot_preview );

private:
    LLView*                     mViewContainer;

    LLColor4                    mColor;
    LLPointer<LLViewerTexture>  mViewerImage[2]; //used to represent the scene when the frame is frozen.
    LLRect                      mImageRect[2];
    S32                         mWidth[2];
    S32                         mHeight[2];
    bool                        mImageScaled[2];
    S32                         mMaxImageSize ;

    //thumbnail image
    LLPointer<LLViewerTexture>  mThumbnailImage ;
    S32                         mThumbnailWidth ;
    S32                         mThumbnailHeight ;
    LLRect                      mPreviewRect ;
    bool                        mThumbnailUpdateLock ;
    bool                        mThumbnailUpToDate ;
    LLRect                      mThumbnailPlaceholderRect;
    bool                        mThumbnailSubsampled; // true if the thumbnail is a subsampled version of the mPreviewImage

    LLPointer<LLViewerTexture>  mBigThumbnailImage ;
    S32                         mBigThumbnailWidth;
    S32                         mBigThumbnailHeight;
    bool                        mBigThumbnailUpToDate;

    S32                         mCurImageIndex;
    // The logic is mPreviewImage (raw frame) -> mFormattedImage (formatted / filtered) -> mPreviewImageEncoded (decoded back, to show artifacts)
    LLPointer<LLImageRaw>       mPreviewImage;
    LLPointer<LLImageRaw>       mPreviewImageEncoded;
    LLPointer<LLImageFormatted> mFormattedImage;
    bool                        mAllowRenderUI;
    bool                        mAllowFullScreenPreview;
    LLFrameTimer                mSnapshotDelayTimer;
    S32                         mShineCountdown;
    LLFrameTimer                mShineAnimTimer;
    F32                         mFlashAlpha;
    bool                        mNeedsFlash;
    LLVector3d                  mPosTakenGlobal;
    S32                         mSnapshotQuality;
    S32                         mDataSize;
    LLSnapshotModel::ESnapshotType              mSnapshotType;
    LLSnapshotModel::ESnapshotFormat    mSnapshotFormat;
    bool                        mSnapshotUpToDate;
    LLFrameTimer                mFallAnimTimer;
    LLVector3                   mCameraPos;
    LLQuaternion                mCameraRot;
    bool                        mSnapshotActive;
    LLSnapshotModel::ESnapshotLayerType mSnapshotBufferType;
    std::string                 mFilterName;
    std::optional<ALSnapshotCutout> mCutout;
    bool                        mCutoutDrawn = true;
    // The last cutout drawn, resolved and not yet over its fill: a change of
    // fill or format lays it down again (mCutoutRelayOnly) instead of drawing
    // the scene again.
    LLPointer<LLImageRaw>       mCutoutResolved;
    bool                        mCutoutRelayOnly = false;

    // mPreviewImage from mCutoutResolved over the current cutout's fill.
    bool layCutoutOverFill();

    static LLPointer<LLImageFormatted> sSaveLocalImage;

public:
    static std::set<LLSnapshotLivePreview*> sList;
    bool                        mKeepAspectRatio ;
    bool                        mForceUpdateSnapshot;
};

#endif // LL_LLSNAPSHOTLIVEPREVIEW_H

