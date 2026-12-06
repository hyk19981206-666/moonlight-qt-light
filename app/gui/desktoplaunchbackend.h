#pragma once

class ComputerManager;
class DesktopLaunchController;
class QObject;

DesktopLaunchController* createDesktopLaunchController(ComputerManager* manager, QObject* parent);
