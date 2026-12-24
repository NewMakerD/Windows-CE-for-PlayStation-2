//
// ps2disp.h - PS2CE display driver (ddi.dll), a GPE driver for the GS.
//
#ifndef __PS2DISP_H_
#define __PS2DISP_H_

class PS2Display : public GPE
{
public:
                    PS2Display(void);
    virtual INT     NumModes(void);
    virtual SCODE   SetMode(INT modeId, HPALETTE *pPalette);
    virtual INT     InVBlank(void);
    virtual SCODE   SetPalette(const PALETTEENTRY *pSource, USHORT firstEntry, USHORT numEntries);
    virtual SCODE   GetModeInfo(GPEMode *pMode, INT modeNumber);
    virtual SCODE   SetPointerShape(GPESurf *pMask, GPESurf *pColorSurface,
                                    INT xHot, INT yHot, INT cx, INT cy);
    virtual SCODE   MovePointer(INT x, INT y);
    virtual void    WaitForNotBusy(void);
    virtual INT     IsBusy(void);
    virtual void    GetPhysicalVideoMemory(unsigned long *pPhysicalBase, unsigned long *pSize);
    virtual SCODE   AllocSurface(GPESurf **ppSurface, INT width, INT height,
                                 EGPEFormat format, INT surfaceFlags);
    virtual SCODE   Line(GPELineParms *pParms, EGPEPhase phase);
    virtual SCODE   BltPrepare(GPEBltParms *pParms);
    virtual SCODE   BltComplete(GPEBltParms *pParms);
    virtual ULONG   GetGraphicsCaps(void);

    SCODE           DirtyLine(GPELineParms *pParms);
    void            RefreshLoop(void);

private:
    void            MarkDirty(LONG top, LONG bottom);
    void            MarkCursorDirty(void);
    void            LogSamplePixels(void);

    GPEMode         m_ModeInfo;
    DWORD           m_dwFramePhys;      // physical frame buffer, 0 if the OAL has none
    BYTE           *m_pFrame;           // what GPE draws into
    DWORD           m_cbStride;
    CRITICAL_SECTION m_csDirty;
    LONG            m_yDirtyTop;        // lines changed since the last upload
    LONG            m_yDirtyBottom;
    HANDLE          m_hRefresh;
    HANDLE          m_hRefreshEvent;    // set when there are lines to upload

    // The mouse pointer (under m_csDirty): shape in GS colours, hot spot,
    // position of the hot spot on the screen.
    PS2GS_CURSOR    m_Cursor;
    LONG            m_xHot;
    LONG            m_yHot;
    LONG            m_xPointer;
    LONG            m_yPointer;
    BOOL            m_fCursorShape;     // the OAL has the shape
    BOOL            m_fCursorVisible;
};

#endif // __PS2DISP_H_
