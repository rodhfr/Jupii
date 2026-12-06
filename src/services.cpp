/* Copyright (C) 2017-2022 Michal Kosciesza <michal@mkiol.net>
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "services.h"

#include "avtransport.h"
#include "contentdirectory.h"
#include "renderingcontrol.h"
#include "directory.h"
#include "settings.h"

#include <QTimer>

Services::Services(QObject* parent)
    : QObject{parent},
      renderingControl{std::make_shared<RenderingControl>(parent)},
      avTransport{std::make_shared<AVTransport>(parent)},
      contentDir{std::make_shared<ContentDirectory>(parent)} {
    auto *settings = Settings::instance();
    auto *directory = Directory::instance();
    connect(avTransport.get(), &Service::initedChanged, this, [this, settings] {
        const auto id = avTransport->getDeviceId();
        if (!id.isEmpty()) settings->setLastRenderer(id);
    }, Qt::QueuedConnection);

    auto *retry = new QTimer(this);
    retry->setInterval(15000);
    connect(retry, &QTimer::timeout, this, [this, directory, settings] {
        const auto id = settings->getLastRenderer();
        if (id.isEmpty() || !directory->getInited() || directory->getBusy() ||
            avTransport->isInitedOrIniting() || avTransport->getBusy() ||
            renderingControl->getBusy())
            return;

        if (avTransport->init(id)) renderingControl->init(id);
    });
    retry->start();
}
