// pdf_writer.hpp — tiny, dependency-free PDF generator.
// Replaces the Python app's optional `reportlab` dependency: this always
// produces a PDF (no extra library needed), covering the monthly-report
// use case (title, summary paragraphs, a simple table, and text blocks).
#pragma once
#include <string>
#include <vector>

namespace app {

class PdfWriter {
public:
    PdfWriter();

    void addTitle(const std::string& text);
    void addHeading(const std::string& text);
    void addText(const std::string& text);   // may contain '\n' for multiple lines
    void addSpacer(double pts = 10);
    // Simple bordered table with a header row. Column weights control relative
    // width (e.g. {3,1,1,1} gives the first column 3x the width of the others);
    // pass an empty vector for equal-width columns.
    void addTable(const std::vector<std::string>& headers,
                  const std::vector<std::vector<std::string>>& rows,
                  const std::vector<float>& columnWeights = {});

    bool save(const std::string& path);

private:
    void newPage();
    void ensureSpace(double needed);
    void drawText(double x, double y, double size, bool bold, const std::string& text);
    void drawLine(double x1, double y1, double x2, double y2);
    std::string sanitize(const std::string& s) const;

    struct Page { std::string content; };
    std::vector<Page> pages_;
    std::string cur_;
    double y_ = 0;
    const double pageW_ = 595.28;  // A4 in points
    const double pageH_ = 841.89;
    const double margin_ = 42;
};

} // namespace app
