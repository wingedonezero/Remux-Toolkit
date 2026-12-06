#include "ToolPage.h"

#include <utility>

ToolPage::ToolPage(ToolContext context, QWidget *parent) : QWidget(parent), context_(std::move(context)) {}

ToolPage::~ToolPage() = default;
