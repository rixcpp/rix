#pragma once

#include <vix/Error.hpp>
#include <vix/Result.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rix
{
  class Request;

  inline constexpr auto malformed_multipart = vix::ErrorIdentity::define<"rix.multipart">(1);
  inline constexpr auto multipart_limit_exceeded = vix::ErrorIdentity::define<"rix.multipart">(2);

  struct MultipartOptions
  {
    // Required when file parts are accepted. Rix creates unpredictable names
    // in this trusted directory and never uses the supplied filename as a path.
    std::string storage_directory;
    std::uint64_t max_total_bytes{64 * 1024 * 1024};
    std::uint64_t max_part_bytes{32 * 1024 * 1024};
    std::size_t max_field_bytes{64 * 1024};
    std::size_t max_parts{32};
    std::size_t max_files{8};
    std::size_t max_header_bytes{8192};
  };

  struct MultipartFile
  {
    std::string field_name;
    std::string filename; // Untrusted metadata; never use as a storage path.
    std::string content_type;
    std::string path; // Caller owns this file after a successful parse.
    std::uint64_t size{};
  };

  struct MultipartForm
  {
    std::vector<std::pair<std::string, std::string>> fields;
    std::vector<MultipartFile> files;
  };

  // Consumes one streaming request body. No files survive a parse failure.
  [[nodiscard]] vix::Result<MultipartForm>
  parse_multipart(Request &, const MultipartOptions & = {});
}
