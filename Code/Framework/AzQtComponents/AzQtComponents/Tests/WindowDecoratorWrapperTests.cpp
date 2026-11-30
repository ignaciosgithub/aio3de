/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include <AzTest/AzTest.h>
#include <AzQtComponents/Components/DockMainWindow.h>
#include <AzQtComponents/Components/FancyDocking.h>
#include <AzQtComponents/Components/StyledDockWidget.h>
#include <AzQtComponents/Components/WindowDecorationWrapper.h>

#include <AzCore/UnitTest/TestTypes.h>
#include <AzCore/std/smart_ptr/make_shared.h>

#include <QApplication>
#include <QCursor>
#include <QDockWidget>
#include <QEvent>
#include <QMainWindow>
#include <QMouseEvent>

namespace AzQtComponents
{
    struct FancyDockingTestAccess
    {
        static void SetFloatingSourceTransparent(FancyDocking& fancyDocking, QDockWidget* source)
        {
            fancyDocking.m_state.floatingSourceTransparent = source;
        }

        static QWidget* DropWidgetUnderMouse(FancyDocking& fancyDocking, const QPoint& globalPosition, QWidget* exclude)
        {
            return fancyDocking.dropWidgetUnderMouse(globalPosition, exclude);
        }
    };

    class FloatingDockGeometryEventFilter
        : public QObject
    {
    public:
        bool eventFilter(QObject* watched, QEvent* event) override
        {
            auto dockWidget = qobject_cast<QDockWidget*>(watched);
            if (!dockWidget || !dockWidget->objectName().startsWith(QStringLiteral("_fancydocking_")))
            {
                return false;
            }

            if (event->type() == QEvent::Show && !m_firstShowSeen)
            {
                m_firstShowSeen = true;
                m_geometryAtFirstShow = dockWidget->geometry();
            }
            else if (event->type() == QEvent::Move && m_firstShowSeen)
            {
                m_movedAfterFirstShow = true;
            }

            return false;
        }

        bool m_firstShowSeen = false;
        bool m_movedAfterFirstShow = false;
        QRect m_geometryAtFirstShow;
    };

    class WindowDecorationWrapperTests
        : public ::UnitTest::LeakDetectionFixture
    {
    public:
        WindowDecorationWrapperTests()
        {
            // Used to initiaize QApplication
            char programName[] = "test";
            char* argv[] = { &programName[0], nullptr };
            int argc = 1;

            // Must be created for widgets to work
            m_application = AZStd::make_unique<QApplication>(argc, argv);
            m_wrapper = AZStd::make_unique<WindowDecorationWrapper>(WindowDecorationWrapper::Option::OptionDisabled);
            m_guest = AZStd::make_unique<QWidget>();
        }

        ~WindowDecorationWrapperTests()
        {
            m_guest.reset();
            m_wrapper.reset();
            m_application.reset();
        }

        AZStd::unique_ptr<QApplication> m_application;
        AZStd::unique_ptr<WindowDecorationWrapper> m_wrapper;
        AZStd::unique_ptr<QWidget> m_guest;
    };

    TEST_F(WindowDecorationWrapperTests, WindowDecorationWrapper_ShrinkWindow_KeepsGuestMinimumSize)
    {
        QSize minimumSize(100, 100);
        m_guest->setMinimumSize(minimumSize);
        m_wrapper->setGuest(m_guest.get());

        m_wrapper->resize(50, 50);

        QSize guestSize = m_guest->size();
        EXPECT_TRUE(guestSize.width() >= minimumSize.width());
        EXPECT_TRUE(guestSize.height() >= minimumSize.height());
    }

    TEST_F(WindowDecorationWrapperTests, FancyDocking_SetsFloatingGeometryAndIgnoresClickWithoutDrag)
    {
        DockMainWindow mainWindow;
        FancyDocking fancyDocking(&mainWindow);
        auto dockWidget = new StyledDockWidget(QStringLiteral("Dock"), &mainWindow);
        dockWidget->setWidget(new QWidget(dockWidget));
        mainWindow.addDockWidget(Qt::LeftDockWidgetArea, dockWidget);
        mainWindow.resize(500, 400);
        mainWindow.show();
        dockWidget->show();
        QApplication::processEvents();

        int dragStateChangeCount = 0;
        QObject::connect(&fancyDocking, &FancyDocking::dragStateChanged, &fancyDocking,
            [&dragStateChangeCount](bool) { ++dragStateChangeCount; });
        const QPoint pressPosition = dockWidget->titleBarWidget()->geometry().center();
        const QPoint globalPressPosition = dockWidget->mapToGlobal(pressPosition);
        QMouseEvent pressEvent(
            QEvent::MouseButtonPress, QPointF(pressPosition), QPointF(globalPressPosition),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(dockWidget, &pressEvent);
        QMouseEvent releaseEvent(
            QEvent::MouseButtonRelease, QPointF(pressPosition), QPointF(globalPressPosition),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(dockWidget, &releaseEvent);
        QApplication::processEvents();
        EXPECT_EQ(dragStateChangeCount, 0);
        EXPECT_FALSE(fancyDocking.IsDragging());

        const QRect expectedGeometry(100, 100, 300, 200);
        FloatingDockGeometryEventFilter eventFilter;
        qApp->installEventFilter(&eventFilter);
        fancyDocking.makeDockWidgetFloating(dockWidget, expectedGeometry);
        QApplication::processEvents();
        qApp->removeEventFilter(&eventFilter);

        EXPECT_TRUE(eventFilter.m_firstShowSeen);
        EXPECT_EQ(expectedGeometry, eventFilter.m_geometryAtFirstShow);
        EXPECT_FALSE(eventFilter.m_movedAfterFirstShow);
    }

    TEST_F(WindowDecorationWrapperTests, FancyDocking_EndsDragWhenMoveReportsNoButtons)
    {
        DockMainWindow mainWindow;
        FancyDocking fancyDocking(&mainWindow);
        auto dockWidget = new StyledDockWidget(QStringLiteral("Dock"), &mainWindow);
        dockWidget->setWidget(new QWidget(dockWidget));
        mainWindow.addDockWidget(Qt::LeftDockWidgetArea, dockWidget);
        mainWindow.resize(500, 400);
        mainWindow.show();
        dockWidget->show();
        QApplication::processEvents();
        const bool originalMouseTracking = mainWindow.hasMouseTracking();
        fancyDocking.makeDockWidgetFloating(dockWidget, QRect(100, 100, 300, 200));
        QApplication::processEvents();

        int dragStartCount = 0;
        int dragEndCount = 0;
        QObject::connect(&fancyDocking, &FancyDocking::dragStateChanged, &fancyDocking,
            [&dragStartCount, &dragEndCount](bool dragging)
            {
                dragging ? ++dragStartCount : ++dragEndCount;
            });

        const QPoint pressPosition = dockWidget->titleBarWidget()->rect().center();
        const QPoint globalPressPosition = dockWidget->mapToGlobal(pressPosition);
        QMouseEvent pressEvent(
            QEvent::MouseButtonPress,
            QPointF(pressPosition),
            QPointF(globalPressPosition),
            Qt::LeftButton,
            Qt::LeftButton,
            Qt::NoModifier);
        QApplication::sendEvent(dockWidget, &pressEvent);

        const QPoint globalMovePosition = globalPressPosition + QPoint(600, 600);
        QCursor::setPos(globalMovePosition);
        const QPoint movePosition = dockWidget->mapFromGlobal(globalMovePosition);
        QMouseEvent moveEvent(
            QEvent::MouseMove,
            QPointF(movePosition),
            QPointF(globalMovePosition),
            Qt::NoButton,
            Qt::LeftButton,
            Qt::NoModifier);
        QApplication::sendEvent(dockWidget, &moveEvent);
        EXPECT_TRUE(fancyDocking.IsDragging());
        EXPECT_TRUE(mainWindow.hasMouseTracking());

        QMouseEvent moveWithoutButtonsEvent(
            QEvent::MouseMove,
            QPointF(mainWindow.mapFromGlobal(globalMovePosition)),
            QPointF(globalMovePosition),
            Qt::NoButton,
            Qt::NoButton,
            Qt::NoModifier);
        QApplication::sendEvent(&mainWindow, &moveWithoutButtonsEvent);
        QApplication::processEvents();

        EXPECT_FALSE(fancyDocking.IsDragging());
        EXPECT_EQ(dragStartCount, 1);
        EXPECT_EQ(dragEndCount, 1);
        EXPECT_EQ(mainWindow.hasMouseTracking(), originalMouseTracking);
    }

    TEST_F(WindowDecorationWrapperTests, FancyDocking_SkipsTransparentFloatingSourceWhenFindingDropTarget)
    {
        DockMainWindow mainWindow;
        FancyDocking fancyDocking(&mainWindow);
        auto targetDockWidget = new StyledDockWidget(QStringLiteral("Target"), &mainWindow);
        targetDockWidget->setWidget(new QWidget(targetDockWidget));
        auto sourceDockWidget = new StyledDockWidget(QStringLiteral("Source"), &mainWindow);
        sourceDockWidget->setWidget(new QWidget(sourceDockWidget));
        mainWindow.addDockWidget(Qt::LeftDockWidgetArea, targetDockWidget);
        mainWindow.addDockWidget(Qt::RightDockWidgetArea, sourceDockWidget);
        mainWindow.resize(600, 400);
        mainWindow.show();
        targetDockWidget->show();
        sourceDockWidget->show();
        QApplication::processEvents();

        QPoint globalPosition = targetDockWidget->mapToGlobal(targetDockWidget->rect().center());
        fancyDocking.makeDockWidgetFloating(sourceDockWidget, QRect(globalPosition - QPoint(50, 50), QSize(200, 120)));
        QApplication::processEvents();

        auto floatingMainWindow = qobject_cast<QMainWindow*>(sourceDockWidget->parentWidget());
        ASSERT_NE(floatingMainWindow, nullptr);
        auto floatingContainer = qobject_cast<QDockWidget*>(floatingMainWindow->parentWidget());
        ASSERT_NE(floatingContainer, nullptr);

        globalPosition = targetDockWidget->mapToGlobal(targetDockWidget->rect().center());
        floatingContainer->setGeometry(QRect(globalPosition - QPoint(50, 50), QSize(200, 120)));
        floatingContainer->setWindowOpacity(0.0);
        floatingContainer->show();
        QApplication::processEvents();

        globalPosition = targetDockWidget->mapToGlobal(targetDockWidget->rect().center());
        ASSERT_TRUE(floatingContainer->frameGeometry().contains(globalPosition));
        ASSERT_TRUE(floatingContainer->isVisible());
        FancyDockingTestAccess::SetFloatingSourceTransparent(fancyDocking, floatingContainer);

        EXPECT_EQ(FancyDockingTestAccess::DropWidgetUnderMouse(fancyDocking, globalPosition, sourceDockWidget), targetDockWidget);
    }

} // namespace AzQtComponents
