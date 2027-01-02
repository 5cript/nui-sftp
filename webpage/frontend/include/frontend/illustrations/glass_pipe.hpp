#pragma once

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/attributes/impl/attribute.hpp>

#include <string>
#include <vector>

namespace NuiSftpPage::Illustrations
{
    /**
     * @brief A piece of pipe in an illustration, seen from the side. Everything is in the units of its drawing.
     */
    struct PipeShape
    {
        /**
         * @brief The closed path around the glass.
         */
        std::string outline;
        /**
         * @brief The line of light along the upper side of the glass.
         */
        std::string shine;
    };

    /**
     * @brief A straight pipe with round ends.
     *
     * @param left Where the glass begins.
     * @param right Where the glass ends.
     * @param middle The height of its centre line.
     * @param radius Half of its thickness.
     */
    PipeShape straightPipe(double left, double right, double middle, double radius);

    /**
     * @brief A pipe like the n of the logo, open at the bottom.
     */
    struct ArchMeasures
    {
        double left;
        double right;
        double top;
        double bottom;
        /**
         * @brief The radius of the two bends, measured at the centre line.
         */
        double bend;
        double radius;
    };

    PipeShape archPipe(ArchMeasures const& measures);

    /**
     * @brief The centre line of an arch, from the lower left end over the top to the lower right one.
     *
     * @param measures The arch.
     * @param excess How far the line goes on below both ends.
     */
    std::string archLine(ArchMeasures const& measures, double excess);

    /**
     * @brief The colours along a pipe, for the defs of a drawing. A colour is a side: local or remote.
     *
     * @param id Unique on the page, pipeGlass refers to it.
     * @param left Where the gradient begins.
     * @param right Where it ends.
     */
    Nui::ElementRenderer pipeGradient(
        std::string const& id,
        double left,
        double right,
        std::string const& first,
        std::string const& middle,
        std::string const& last
    );

    /**
     * @brief Draws the glass of a pipe. The fill is the gradient with the given id.
     */
    Nui::ElementRenderer pipeGlass(PipeShape const& shape, std::string const& gradient);

    /**
     * @brief Blocks of data that move along a straight line.
     *
     * The stylesheet moves them with --block, --gap and --round, the time a block takes to the place of the next one.
     *
     * @param line The line.
     * @param attributes For example a class and a style.
     */
    Nui::ElementRenderer pipeFlow(std::string const& line, std::vector<Nui::Attribute> attributes);

    /**
     * @brief The values for pipeFlow as a style.
     *
     * @param speed Units of the drawing in a second.
     */
    std::string flowStyle(double speed);

    struct ChunkMeasures
    {
        /**
         * @brief How many there are on the whole way.
         */
        int count;
        double length;
        double height;
    };

    /**
     * @brief A fixed number of whole chunks that travel from one end of a line to the other, one after the other.
     *
     * For the stylesheet each of them has --way, from 0 at the start of the line to 1 at its end. All of them get there
     * in
     * --round. With --first-half, a percentage, the first half of the way takes that share of the time.
     *
     * @param line The line.
     * @param measures The chunks.
     * @param attributes Of the group around them, for example a class and a style.
     */
    Nui::ElementRenderer
    pipeChunks(std::string const& line, ChunkMeasures const& measures, std::vector<Nui::Attribute> attributes);
}
