#include "LiveVoice.h"

struct LiveVoice::Impl {};

LiveVoice::LiveVoice(QObject *parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()) {}

LiveVoice::~LiveVoice() = default;

bool LiveVoice::isAvailable() {
    return false;
}

bool LiveVoice::isActive() const {
    return false;
}

void LiveVoice::start() {
    emit failed(QStringLiteral("Live speech recognition is not available on this platform."));
}

void LiveVoice::stop() {}

void LiveVoice::cancel() {}
