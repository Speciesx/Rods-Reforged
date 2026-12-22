/*
    This source file is part of Rigs of Rods

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "ZipWriter.h"

#include <OgreDeflate.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>

using namespace RoR;

static const Ogre::uint16 METHOD_STORE = 0;
static const Ogre::uint16 METHOD_DEFLATE = 8;
static const Ogre::uint16 VERSION = 20;               //!< 2.0, for deflate
static const Ogre::uint16 FLAG_UTF8_NAMES = 1 << 11;

/// Little endian
static std::string Bytes(Ogre::uint32 value, int count)
{
    std::string bytes;
    for (int i = 0; i < count; i++)
    {
        bytes += static_cast<char>((value >> (8 * i)) & 0xFF);
    }
    return bytes;
}

/// Receives the compressed data
class StringStream: public Ogre::DataStream
{
public:
    StringStream(): Ogre::DataStream(Ogre::DataStream::WRITE) {}

    size_t read(void*, size_t) override { return 0; }
    size_t write(const void* buffer, size_t count) override
    {
        content.append(static_cast<const char*>(buffer), count);
        return count;
    }
    void skip(long) override {}
    void seek(size_t) override {}
    size_t tell() const override { return content.size(); }
    bool eof() const override { return true; }
    void close() override {}

    std::string content;
};

ZipWriter::ZipWriter(std::string const& path, std::string const& temp_path):
    m_stream(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc), m_temp_path(temp_path)
{
    if (!m_stream)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Can't create " + path, "ZipWriter");
    }
    const std::time_t now = std::time(nullptr);
    if (std::tm const* local = std::localtime(&now))
    {
        m_time = *local;
    }
}

Ogre::uint32 ZipWriter::ComputeChecksum(std::string const& data)
{
    static const std::array<Ogre::uint32, 256> table = []
    {
        std::array<Ogre::uint32, 256> t;
        for (Ogre::uint32 i = 0; i < 256; i++)
        {
            Ogre::uint32 value = i;
            for (int bit = 0; bit < 8; bit++)
            {
                value = (value & 1) ? (value >> 1) ^ 0xEDB88320u : value >> 1;
            }
            t[i] = value;
        }
        return t;
    }();

    Ogre::uint32 checksum = 0xFFFFFFFFu;
    for (char c : data)
    {
        checksum = table[(checksum ^ static_cast<unsigned char>(c)) & 0xFF] ^ (checksum >> 8);
    }
    return ~checksum;
}

void ZipWriter::Write(std::string const& bytes)
{
    m_stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!m_stream)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Can't write the ZIP file, is the disk full?", "ZipWriter::Write");
    }
    m_position += bytes.size();
    if (m_position > std::numeric_limits<Ogre::uint32>::max())
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "The ZIP file gets larger than 4 GB", "ZipWriter::Write");
    }
}

std::string ZipWriter::Compress(std::string const& data) const
{
    auto target = std::make_shared<StringStream>();
    {
        Ogre::DeflateStream stream("", target, Ogre::DeflateStream::Deflate, m_temp_path);
        stream.write(data.data(), data.size());
        stream.close();
    }
    return target->content;
}

std::string ZipWriter::ComposeHeader(Record const& record) const
{
    const Ogre::uint32 time = (m_time.tm_hour << 11) | (m_time.tm_min << 5) | (m_time.tm_sec / 2);
    const Ogre::uint32 date = (std::max(m_time.tm_year - 80, 0) << 9) | ((m_time.tm_mon + 1) << 5) | m_time.tm_mday;
    return Bytes(VERSION, 2) + Bytes(FLAG_UTF8_NAMES, 2) + Bytes(record.method, 2) + Bytes(time, 2) + Bytes(date, 2)
        + Bytes(record.checksum, 4) + Bytes(record.packed_size, 4) + Bytes(record.size, 4)
        + Bytes(static_cast<Ogre::uint32>(record.name.size()), 2) + Bytes(0, 2); // No extra field
}

Ogre::uint32 ZipWriter::AddFile(std::string const& name, std::string const& data)
{
    if (data.size() > std::numeric_limits<Ogre::uint32>::max() || m_records.size() >= std::numeric_limits<Ogre::uint16>::max())
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Too large for a ZIP file: " + name, "ZipWriter::AddFile");
    }

    const std::string compressed = data.empty() ? std::string() : this->Compress(data);
    const bool is_smaller = !compressed.empty() && compressed.size() < data.size();
    std::string const& packed = is_smaller ? compressed : data;

    Record record;
    record.name = name;
    record.checksum = ComputeChecksum(data);
    record.packed_size = static_cast<Ogre::uint32>(packed.size());
    record.size = static_cast<Ogre::uint32>(data.size());
    record.offset = static_cast<Ogre::uint32>(m_position);
    record.method = is_smaller ? METHOD_DEFLATE : METHOD_STORE;
    this->Write(Bytes(0x04034b50, 4) + this->ComposeHeader(record) + name);
    this->Write(packed);
    m_records.push_back(record);
    return record.checksum;
}

void ZipWriter::Finish()
{
    const Ogre::uint32 start = static_cast<Ogre::uint32>(m_position);
    for (Record const& record : m_records)
    {
        this->Write(Bytes(0x02014b50, 4) + Bytes(VERSION, 2) + this->ComposeHeader(record)
            + Bytes(0, 2) + Bytes(0, 2) + Bytes(0, 2) + Bytes(0, 4) // Comment, disk, attributes
            + Bytes(record.offset, 4) + record.name);
    }
    const Ogre::uint32 count = static_cast<Ogre::uint32>(m_records.size());
    const Ogre::uint32 size = static_cast<Ogre::uint32>(m_position) - start;
    this->Write(Bytes(0x06054b50, 4) + Bytes(0, 2) + Bytes(0, 2) + Bytes(count, 2) + Bytes(count, 2)
        + Bytes(size, 4) + Bytes(start, 4) + Bytes(0, 2));
    m_stream.close();
    if (!m_stream)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Can't write the ZIP file, is the disk full?", "ZipWriter::Finish");
    }
}
