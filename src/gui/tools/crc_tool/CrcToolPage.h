// The CRC/MD5 integrity tool's page: three tabs (CRC Append, MD5 Manifest,
// Verify), laid out and coloured as the Python tool's
// (python/remux_toolkit/tools/crc_tool/crc_tool_gui.py). The work is
// src/tools/crc_tool; each tab runs it on a Worker of its own.

#ifndef RTK_GUI_CRC_TOOL_PAGE_H
#define RTK_GUI_CRC_TOOL_PAGE_H

#include "ToolPage.h"
#include "base/tool_settings.h"

class CrcAppendTab;
class Md5ManifestTab;
class VerifyTab;

class CrcToolPage : public ToolPage {
  public:
    CrcToolPage(const ToolContext &context, QWidget *parent);

    void saveSettings() override;
    void shutdown() override;

  private:
    rtk::ToolSettings settings_;
    CrcAppendTab *append_ = nullptr;
    Md5ManifestTab *manifest_ = nullptr;
    VerifyTab *verify_ = nullptr;
};

#endif
