#include "pdf_writer.hpp"
#include <fstream>
#include <sstream>
#include <cstdio>

namespace app {

PdfWriter::PdfWriter() {
    newPage();
}

void PdfWriter::newPage() {
    if (!cur_.empty() || !pages_.empty()) {
        pages_.push_back({cur_});
    }
    cur_.clear();
    y_ = pageH_ - margin_;
}

void PdfWriter::ensureSpace(double needed) {
    if (y_ - needed < margin_) newPage();
}

std::string PdfWriter::sanitize(const std::string& s) const {
    // Built-in PDF fonts use WinAnsiEncoding, which doesn't cover most of
    // Unicode. Common punctuation (em/en dash, ellipsis, bullet, curly
    // quotes) is mapped to a plain-ASCII equivalent; anything else outside
    // printable ASCII (emoji, box-drawing chars) is dropped rather than
    // risking a corrupt content stream.
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\') { out += "\\\\"; ++i; continue; }
        if (c == '(')  { out += "\\("; ++i; continue; }
        if (c == ')')  { out += "\\)"; ++i; continue; }
        if (c == '\r') { ++i; continue; }
        if (c == '\n') { out += ' '; ++i; continue; }
        if (c >= 0x20 && c < 0x7F) { out += (char)c; ++i; continue; }
        if (c == 0xE2 && i + 2 < s.size()) {
            unsigned char b1 = (unsigned char)s[i+1], b2 = (unsigned char)s[i+2];
            if (b1 == 0x80) {
                if (b2 == 0x94 || b2 == 0x93) out += '-';        // — or –
                else if (b2 == 0xA6) out += "...";               // …
                else if (b2 == 0x9C || b2 == 0x9D) out += '"';   // “ ”
                else if (b2 == 0x98 || b2 == 0x99) out += '\'';  // ‘ ’
                // else: unsupported punctuation, drop
            }
            i += 3;
            continue;
        }
        if (c >= 0xC0) { ++i; continue; } // unsupported multi-byte UTF-8 (e.g. emoji lead byte); skip
        ++i; // stray continuation byte
    }
    return out;
}

void PdfWriter::drawText(double x, double y, double size, bool bold, const std::string& text) {
    std::string t = sanitize(text);
    std::ostringstream os;
    os << "BT /" << (bold ? "F2" : "F1") << " " << size << " Tf "
       << x << " " << y << " Td (" << t << ") Tj ET\n";
    cur_ += os.str();
}

void PdfWriter::drawLine(double x1, double y1, double x2, double y2) {
    std::ostringstream os;
    os << "0.5 w " << x1 << " " << y1 << " m " << x2 << " " << y2 << " l S\n";
    cur_ += os.str();
}

void PdfWriter::addTitle(const std::string& text) {
    ensureSpace(28);
    drawText(margin_, y_, 20, true, text);
    y_ -= 28;
}

void PdfWriter::addHeading(const std::string& text) {
    ensureSpace(20);
    drawText(margin_, y_, 13, true, text);
    y_ -= 18;
}

void PdfWriter::addText(const std::string& text) {
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        ensureSpace(14);
        drawText(margin_, y_, 10, false, line);
        y_ -= 14;
    }
}

void PdfWriter::addSpacer(double pts) {
    y_ -= pts;
    if (y_ < margin_) newPage();
}

void PdfWriter::addTable(const std::vector<std::string>& headers,
                          const std::vector<std::vector<std::string>>& rows,
                          const std::vector<float>& columnWeights) {
    if (headers.empty()) return;
    double tableW = pageW_ - 2 * margin_;
    double rowH = 16;
    const double fontSize = 8.0;
    const double avgCharW = fontSize * 0.52; // conservative average glyph width for Helvetica at this size

    std::vector<double> colW(headers.size());
    std::vector<double> colX(headers.size());
    if (columnWeights.size() == headers.size()) {
        float totalW = 0;
        for (float w : columnWeights) totalW += w;
        double x = margin_;
        for (size_t i = 0; i < headers.size(); ++i) {
            colW[i] = tableW * (columnWeights[i] / totalW);
            colX[i] = x;
            x += colW[i];
        }
    } else {
        double w = tableW / (double)headers.size();
        for (size_t i = 0; i < headers.size(); ++i) { colW[i] = w; colX[i] = margin_ + i * w; }
    }

    auto fitCell = [&](std::string cell, double width) -> std::string {
        int maxChars = std::max(1, (int)((width - 6) / avgCharW));
        if ((int)cell.size() > maxChars) {
            if (maxChars <= 3) return cell.substr(0, maxChars);
            return cell.substr(0, maxChars - 1) + "\xE2\x80\xA6";
        }
        return cell;
    };

    auto drawRow = [&](const std::vector<std::string>& cells, bool isHeader) {
        ensureSpace(rowH + 2);
        double top = y_;
        for (size_t i = 0; i < headers.size(); ++i) {
            std::string cell = i < cells.size() ? cells[i] : "";
            cell = fitCell(cell, colW[i]);
            drawText(colX[i] + 3, top - 11, fontSize, isHeader, cell);
        }
        drawLine(margin_, top - rowH + 4, margin_ + tableW, top - rowH + 4);
        for (size_t i = 0; i <= headers.size(); ++i) {
            double gx = i < headers.size() ? colX[i] : margin_ + tableW;
            drawLine(gx, top + 4, gx, top - rowH + 4);
        }
        y_ -= rowH;
    };

    drawRow(headers, true);
    for (auto& r : rows) drawRow(r, false);
}

bool PdfWriter::save(const std::string& path) {
    pages_.push_back({cur_});

    std::ostringstream pdf;
    std::vector<size_t> offsets;
    auto writeObj = [&](int num, const std::string& body) {
        offsets.resize(std::max(offsets.size(), (size_t)num + 1));
        offsets[num] = pdf.str().size();
        pdf << num << " 0 obj\n" << body << "\nendobj\n";
    };

    pdf << "%PDF-1.4\n";

    int numPages = (int)pages_.size();
    // Object numbering: 1=Catalog, 2=Pages, 3=Font(F1 regular), 4=Font(F2 bold)
    // then for each page i (0-based): content obj = 5 + i*2, page obj = 6 + i*2
    writeObj(1, "<< /Type /Catalog /Pages 2 0 R >>");

    std::ostringstream kids;
    kids << "[ ";
    for (int i = 0; i < numPages; ++i) kids << (6 + i * 2) << " 0 R ";
    kids << "]";
    std::ostringstream pagesObj;
    pagesObj << "<< /Type /Pages /Kids " << kids.str() << " /Count " << numPages << " >>";
    writeObj(2, pagesObj.str());

    writeObj(3, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    writeObj(4, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>");

    // Object numbers: content_i = 5 + 2*i, page_i = 6 + 2*i
    for (int i = 0; i < numPages; ++i) {
        int contentNum = 5 + 2 * i;
        int pageNum = 6 + 2 * i;
        const std::string& body = pages_[i].content;
        std::ostringstream stream;
        stream << "<< /Length " << body.size() << " >>\nstream\n" << body << "endstream";
        writeObj(contentNum, stream.str());

        std::ostringstream pageObj;
        pageObj << "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " << pageW_ << " " << pageH_ << "] "
                << "/Resources << /Font << /F1 3 0 R /F2 4 0 R >> >> "
                << "/Contents " << contentNum << " 0 R >>";
        writeObj(pageNum, pageObj.str());
    }

    size_t xrefStart = pdf.str().size();
    int totalObjs = 5 + 2 * numPages; // object ids 0..(4+2n): 0=free, 1..4=fixed objs, then 2 per page
    std::ostringstream xref;
    xref << "xref\n0 " << totalObjs << "\n";
    xref << "0000000000 65535 f \n";
    for (int i = 1; i < totalObjs; ++i) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%010zu 00000 n \n", i < (int)offsets.size() ? offsets[i] : 0);
        xref << buf;
    }
    pdf << xref.str();
    pdf << "trailer\n<< /Size " << totalObjs << " /Root 1 0 R >>\nstartxref\n" << xrefStart << "\n%%EOF";

    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    std::string out = pdf.str();
    f.write(out.data(), (std::streamsize)out.size());
    return true;
}

} // namespace app
