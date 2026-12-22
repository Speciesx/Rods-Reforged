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

/// @file
/// @brief Writes ZIP files; OGRE only reads them.

#pragma once

#include <Ogre.h>

#include <ctime>
#include <fstream>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Application
/// @{

/// Up to 4 GB and 65535 files. Throws `Ogre::Exception` on errors. Paths are UTF-8.
class ZipWriter
{
public:
    /// `temp_path`: scratch file for the compression
    ZipWriter(std::string const& path, std::string const& temp_path);

    Ogre::uint32 AddFile(std::string const& name, std::string const& data); //!< Returns the checksum
    void Finish(); //!< Without this the file is unusable

    static Ogre::uint32 ComputeChecksum(std::string const& data); //!< CRC-32

private:
    struct Record
    {
        std::string  name;
        Ogre::uint32 checksum, packed_size, size, offset;
        Ogre::uint16 method;
    };
    void Write(std::string const& bytes);
    std::string ComposeHeader(Record const& record) const; //!< The part which local and central headers share
    std::string Compress(std::string const& data) const;

    std::ofstream       m_stream;
    std::string         m_temp_path;
    std::vector<Record> m_records;
    Ogre::uint64        m_position = 0;
    std::tm             m_time = {};
};

/// @} // addtogroup Application

} // namespace RoR
