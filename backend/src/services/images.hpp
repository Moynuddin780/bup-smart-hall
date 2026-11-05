// Image decoding / re-encoding for uploads (OpenCV): EXIF orientation, crop, resize, JPEG.
#pragma once
#include <optional>
#include <string>

#include <opencv2/core.hpp>

namespace images {

std::optional<cv::Mat> decode(const std::string& bytes);          // BGR, EXIF orientation applied
std::optional<cv::Mat> read(const std::string& path);
cv::Mat fit_square(const cv::Mat& img, int size);                   // PIL ImageOps.fit (centre crop)
cv::Mat thumbnail(const cv::Mat& img, int max_side);                // PIL Image.thumbnail
bool write_jpeg(const cv::Mat& img, const std::string& path, int quality);
std::string encode_jpeg(const cv::Mat& img, int quality);

}  // namespace images
