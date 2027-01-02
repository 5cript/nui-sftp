#pragma once

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief A size the window of the app is laid out for. The page draws it scaled.
     */
    struct WindowLayout
    {
        /** @brief Names the picture before the start, walkthrough-window-<name>-dark and -light. */
        char const* name;
        double width;
        double height;
        /** @brief How much of the width the file explorer takes, so that a column has three tiles in a row. */
        double explorerShare;
    };

    struct PlacedWindow
    {
        WindowLayout layout;
        double scale;
    };

    /**
     * @brief Picks the largest layout whose text stays readable, and the scale that makes it fit.
     *
     * @param width The pixels the page has beside each other.
     * @param height The pixels between the steps and the lower end of the browser window. In a low browser window the
     *        result is taller than that, text below a certain size helps nobody.
     */
    PlacedWindow placeWindow(double width, double height);
}
