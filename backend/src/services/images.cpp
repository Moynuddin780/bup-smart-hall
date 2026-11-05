#include "services/images.hpp"

#include <fstream>
#include <sstream>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace images {

std::optional<cv::Mat> decode(const std::string& bytes) {
    if (bytes.empty()) return std::nullopt;
    std::vector<uchar> buf(bytes.begin(), bytes.end());
    cv::Mat img;
    try {
        img = cv::imdecode(buf, cv::IMREAD_COLOR);   // IMREAD_COLOR honours EXIF orientation
    } catch (const cv::Exception&) {
        return std::nullopt;
    }
    if (img.empty()) return std::nullopt;
    return img;
}

std::optional<cv::Mat> read(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss;
    ss << f.rdbuf();
    return decode(ss.str());
}

cv::Mat fit_square(const cv::Mat& img, int size) {
    int w = img.cols, h = img.rows;
    int side = std::min(w, h);
    cv::Rect roi((w - side) / 2, (h - side) / 2, side, side);
    cv::Mat out;
    cv::resize(img(roi), out, cv::Size(size, size), 0, 0, cv::INTER_LANCZOS4);
    return out;
}

cv::Mat thumbnail(const cv::Mat& img, int max_side) {
    int w = img.cols, h = img.rows;
    if (w <= max_side && h <= max_side) return img;
    double scale = std::min(static_cast<double>(max_side) / w, static_cast<double>(max_side) / h);
    int nw = std::max(1, static_cast<int>(std::round(w * scale))), nh = std::max(1, static_cast<int>(std::round(h * scale)));
    cv::Mat out;
    cv::resize(img, out, cv::Size(nw, nh), 0, 0, cv::INTER_AREA);
    return out;
}

std::string encode_jpeg(const cv::Mat& img, int quality) {
    std::vector<uchar> buf;
    cv::imencode(".jpg", img, buf, {cv::IMWRITE_JPEG_QUALITY, quality});
    return std::string(buf.begin(), buf.end());
}

bool write_jpeg(const cv::Mat& img, const std::string& path, int quality) {
    std::string data = encode_jpeg(img, quality);
    std::ofstream f(path, std::ios::binary);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
}

}  // namespace images
