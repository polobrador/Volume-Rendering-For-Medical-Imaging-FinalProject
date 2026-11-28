#include "dicom_loader.h"

#include <gdcmImageReader.h>
#include <gdcmReader.h>
#include <gdcmStringFilter.h>
#include <gdcmTag.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/geometric.hpp>
#include <glm/common.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace
{
	// Header fields of one DICOM file that folder inspection needs.
	struct SliceHeader
	{
		std::filesystem::path path;
		std::string seriesKey;          // (0020,000E) Series Instance UID; the folder path if missing
		std::string modality;           // (0008,0060) Modality, must be "CT"
		std::string seriesNumber;       // (0020,0011) Series Number (label only)
		std::string seriesDescription;  // (0008,103E) Series Description (label only)
		std::string protocolName;       // (0018,1030) Protocol Name (label only)
		std::string acquisitionNumber;  // (0020,0012) Acquisition Number (grouping)
		std::string temporalPosition;   // (0020,0100) Temporal Position Identifier (grouping)
		double numberOfFrames = 1.0;    // (0028,0008) Number of Frames; 1 if missing
		unsigned int rows = 0;          // (0028,0010) Rows
		unsigned int columns = 0;       // (0028,0011) Columns
		bool hasPixelSpacing = false;
		glm::dvec2 pixelSpacing{};      // (0028,0030) Pixel Spacing: row spacing, column spacing (mm)
		bool hasPosition = false;
		glm::dvec3 imagePosition{};     // (0020,0032) Image Position (Patient): first pixel, mm
		bool hasOrientation = false;
		glm::dvec3 rowDirection{};      // (0020,0037) Image Orientation (Patient), values 1-3
		glm::dvec3 columnDirection{};   // (0020,0037) Image Orientation (Patient), values 4-6
		bool hasSliceCoordinate = false;
		double sliceCoordinate = 0.0;   // imagePosition projected onto this slice's normal (mm)
	};

	const gdcm::Tag seriesInstanceUidTag(0x0020, 0x000e);
	const gdcm::Tag modalityTag(0x0008, 0x0060);
	const gdcm::Tag seriesNumberTag(0x0020, 0x0011);
	const gdcm::Tag seriesDescriptionTag(0x0008, 0x103e);
	const gdcm::Tag protocolNameTag(0x0018, 0x1030);
	const gdcm::Tag acquisitionNumberTag(0x0020, 0x0012);
	const gdcm::Tag temporalPositionTag(0x0020, 0x0100);
	const gdcm::Tag numberOfFramesTag(0x0028, 0x0008);
	const gdcm::Tag rowsTag(0x0028, 0x0010);
	const gdcm::Tag columnsTag(0x0028, 0x0011);
	const gdcm::Tag pixelSpacingTag(0x0028, 0x0030);
	const gdcm::Tag imagePositionTag(0x0020, 0x0032);
	const gdcm::Tag imageOrientationTag(0x0020, 0x0037);

	// The slice normal is perpendicular to the image plane: row direction x column direction.
	glm::dvec3 sliceNormal(const glm::dvec3& rowDirection, const glm::dvec3& columnDirection)
	{
		return glm::cross(rowDirection, columnDirection);
	}

	glm::dvec3 sliceNormal(const SliceHeader& slice)
	{
		return sliceNormal(slice.rowDirection, slice.columnDirection);
	}

	// True when every component of a and b differs by at most tolerance.
	template <typename Vector>
	bool nearlyEqual(const Vector& a, const Vector& b, double tolerance)
	{
		return glm::all(glm::lessThanEqual(glm::abs(a - b), Vector(tolerance)));
	}

	std::string makePrintable(const std::string& value)
	{
		std::string printable;
		printable.reserve(value.size());
		for (unsigned char character : value)
			printable.push_back(std::isprint(character) || character == '\\' ? static_cast<char>(character) : ' ');

		const size_t first = printable.find_first_not_of(" \t");
		if (first == std::string::npos)
			return {};
		const size_t last = printable.find_last_not_of(" \t");
		return printable.substr(first, last - first + 1);
	}

	std::string tagValue(const gdcm::StringFilter& stringFilter,
		const gdcm::DataSet& dataSet, const gdcm::Tag& tag)
	{
		if (!dataSet.FindDataElement(tag))
			return {};
		return makePrintable(stringFilter.ToString(tag));
	}

	// Parses a DICOM multi-value string such as "0.7\0.7" into numbers.
	// Returns an empty list if any component is not a finite number.
	std::vector<double> parseComponents(const std::string& value)
	{
		std::vector<double> components;
		std::stringstream stream(value);
		std::string component;
		while (std::getline(stream, component, '\\'))
		{
			try
			{
				size_t parsedLength = 0;
				const double parsed = std::stod(component, &parsedLength);
				if (parsedLength != component.size() || !std::isfinite(parsed))
					return {};
				components.push_back(parsed);
			}
			catch (const std::exception&)
			{
				return {};
			}
		}
		return components;
	}

	double parseScalar(const std::string& value, double fallback = 0.0)
	{
		try
		{
			size_t parsedLength = 0;
			const double parsed = std::stod(value, &parsedLength);
			return parsedLength == value.size() && std::isfinite(parsed) ? parsed : fallback;
		}
		catch (const std::exception&)
		{
			return fallback;
		}
	}

	unsigned int parseCount(const std::string& value)
	{
		const double parsed = parseScalar(value);
		return parsed > 0.0 ? static_cast<unsigned int>(parsed) : 0;
	}

	// Reads only the header tags listed above (not the pixel data).
	bool readSlice(const std::filesystem::path& path, SliceHeader& slice)
	{
		slice.path = path;
		const std::set<gdcm::Tag> selectedTags = {
			seriesInstanceUidTag, modalityTag, seriesNumberTag, seriesDescriptionTag,
			protocolNameTag, acquisitionNumberTag, temporalPositionTag, numberOfFramesTag,
			rowsTag, columnsTag, pixelSpacingTag, imagePositionTag, imageOrientationTag
		};

		gdcm::Reader reader;
		const std::string nativePath = path.string();
		reader.SetFileName(nativePath.c_str());
		if (!reader.ReadSelectedTags(selectedTags))
			return false;

		const gdcm::File& file = reader.GetFile();
		const gdcm::DataSet& dataSet = file.GetDataSet();
		gdcm::StringFilter stringFilter;
		stringFilter.SetFile(file);
		auto read = [&](const gdcm::Tag& tag) { return tagValue(stringFilter, dataSet, tag); };

		slice.seriesKey = read(seriesInstanceUidTag);
		if (slice.seriesKey.empty())
			slice.seriesKey = path.parent_path().string();
		slice.modality = read(modalityTag);
		slice.seriesNumber = read(seriesNumberTag);
		slice.seriesDescription = read(seriesDescriptionTag);
		slice.protocolName = read(protocolNameTag);
		slice.acquisitionNumber = read(acquisitionNumberTag);
		slice.temporalPosition = read(temporalPositionTag);
		slice.numberOfFrames = parseScalar(read(numberOfFramesTag), 1.0);
		slice.rows = parseCount(read(rowsTag));
		slice.columns = parseCount(read(columnsTag));

		const std::vector<double> spacing = parseComponents(read(pixelSpacingTag));
		slice.hasPixelSpacing = spacing.size() == 2;
		if (slice.hasPixelSpacing)
			slice.pixelSpacing = glm::dvec2(spacing[0], spacing[1]);

		const std::vector<double> position = parseComponents(read(imagePositionTag));
		slice.hasPosition = position.size() == 3;
		if (slice.hasPosition)
			slice.imagePosition = glm::dvec3(position[0], position[1], position[2]);

		const std::vector<double> orientation = parseComponents(read(imageOrientationTag));
		slice.hasOrientation = orientation.size() == 6;
		if (slice.hasOrientation)
		{
			slice.rowDirection = glm::dvec3(orientation[0], orientation[1], orientation[2]);
			slice.columnDirection = glm::dvec3(orientation[3], orientation[4], orientation[5]);
		}

		if (slice.hasPosition && slice.hasOrientation)
		{
			slice.sliceCoordinate = glm::dot(slice.imagePosition, sliceNormal(slice));
			slice.hasSliceCoordinate = std::isfinite(slice.sliceCoordinate);
		}
		return true;
	}

	// Slices with the same key are stacked together: same series, same
	// acquisition and same time point.
	std::string acquisitionGroupKey(const SliceHeader& slice)
	{
		return slice.seriesKey + '\x1f' +
			(slice.acquisitionNumber.empty() ? "<unspecified>" : slice.acquisitionNumber) + '\x1f' +
			(slice.temporalPosition.empty() ? "<unspecified>" : slice.temporalPosition);
	}

	std::string makeAcquisitionLabel(const std::vector<SliceHeader>& slices)
	{
		const SliceHeader& first = slices.front();
		std::ostringstream label;
		label << "CT";
		if (!first.seriesNumber.empty())
			label << " series " << first.seriesNumber;
		if (!first.seriesDescription.empty())
			label << " - " << first.seriesDescription;
		else if (!first.protocolName.empty())
			label << " - " << first.protocolName;
		label << " - acquisition "
			<< (first.acquisitionNumber.empty() ? "<not present>" : first.acquisitionNumber);
		if (!first.temporalPosition.empty())
			label << ", time " << first.temporalPosition;
		label << " (" << slices.size() << " slices)";
		return label.str();
	}

	// Sorts the slices of one acquisition in space and checks that they form
	// a regular grid (same size, orientation and spacing, evenly spaced).
	DicomAcquisitionSummary summarizeAcquisition(std::vector<SliceHeader>& slices)
	{
		DicomAcquisitionSummary summary;
		summary.sliceCount = slices.size();
		summary.label = makeAcquisitionLabel(slices);
		if (slices.empty())
			return summary;

		// Sort along the normal of the first slice that has position and orientation.
		// Instance numbers and file names are not used for the order.
		const auto firstPositioned = std::find_if(slices.begin(), slices.end(),
			[](const SliceHeader& slice) { return slice.hasSliceCoordinate; });
		const bool hasOrientation = firstPositioned != slices.end();
		const glm::dvec3 referenceRow = hasOrientation ? firstPositioned->rowDirection : glm::dvec3(0.0);
		const glm::dvec3 referenceColumn = hasOrientation ? firstPositioned->columnDirection : glm::dvec3(0.0);
		const glm::dvec3 referenceNormal = sliceNormal(referenceRow, referenceColumn);
		std::stable_sort(slices.begin(), slices.end(), [hasOrientation, &referenceNormal](
			const SliceHeader& left, const SliceHeader& right)
		{
			if (left.hasPosition != right.hasPosition)
				return left.hasPosition;
			if (hasOrientation && left.hasPosition)
				return glm::dot(left.imagePosition, referenceNormal) <
					glm::dot(right.imagePosition, referenceNormal);
			return left.path < right.path;
		});

		const SliceHeader& first = slices.front();
		summary.rows = first.rows;
		summary.columns = first.columns;
		if (first.hasPixelSpacing)
		{
			summary.rowSpacingMm = first.pixelSpacing.x;
			summary.columnSpacingMm = first.pixelSpacing.y;
		}
		if (hasOrientation)
		{
			summary.orientation = { referenceRow.x, referenceRow.y, referenceRow.z,
				referenceColumn.x, referenceColumn.y, referenceColumn.z };
		}
		if (first.hasPosition)
			summary.originMm = { first.imagePosition.x, first.imagePosition.y, first.imagePosition.z };

		// Every slice must match the first one in size, orientation and pixel spacing.
		bool consistentGeometry = hasOrientation && first.hasPosition &&
			summary.rows > 0 && summary.columns > 0 &&
			summary.rowSpacingMm > 0.0 && summary.columnSpacingMm > 0.0;
		std::vector<double> coordinates;
		for (const SliceHeader& slice : slices)
		{
			if (slice.numberOfFrames > 1.0)
				++summary.multiFrameInstanceCount;

			consistentGeometry = consistentGeometry &&
				slice.rows == summary.rows &&
				slice.columns == summary.columns &&
				slice.hasOrientation &&
				nearlyEqual(slice.rowDirection, referenceRow, 1e-4) &&
				nearlyEqual(slice.columnDirection, referenceColumn, 1e-4) &&
				slice.hasPixelSpacing == first.hasPixelSpacing &&
				nearlyEqual(slice.pixelSpacing, first.pixelSpacing, 1e-5) &&
				slice.hasPosition;

			summary.orderedFiles.push_back(slice.path);
			if (slice.hasSliceCoordinate)
				coordinates.push_back(slice.sliceCoordinate);
		}

		// Slices closer than 0.01 mm along the normal count as the same position.
		std::sort(coordinates.begin(), coordinates.end());
		std::vector<double> uniqueCoordinates;
		for (double coordinate : coordinates)
		{
			if (uniqueCoordinates.empty() ||
				std::abs(coordinate - uniqueCoordinates.back()) > 0.01)
				uniqueCoordinates.push_back(coordinate);
			else
				++summary.duplicatePositionCount;
		}

		// Slice spacing comes from the positions, not from Slice Thickness (0018,0050).
		std::vector<double> gaps;
		for (size_t index = 1; index < uniqueCoordinates.size(); ++index)
			gaps.push_back(uniqueCoordinates[index] - uniqueCoordinates[index - 1]);
		if (!gaps.empty())
		{
			const auto [minimumGap, maximumGap] = std::minmax_element(gaps.begin(), gaps.end());
			double gapSum = 0.0;
			for (double gap : gaps)
				gapSum += gap;
			summary.minimumSliceSpacingMm = *minimumGap;
			summary.maximumSliceSpacingMm = *maximumGap;
			summary.meanSliceSpacingMm = gapSum / gaps.size();
			summary.hasRegularSliceSpacing =
				*maximumGap - *minimumGap <= std::max(0.01, summary.meanSliceSpacingMm * 0.01);
			consistentGeometry = consistentGeometry && summary.hasRegularSliceSpacing;

			// The step vector is the average 3D move from one slice to the next.
			// It also handles series whose slices shift sideways (not only along the normal).
			if (hasOrientation)
			{
				const bool allPositionsAvailable = std::all_of(slices.begin(), slices.end(),
					[](const SliceHeader& slice) { return slice.hasPosition; });
				if (allPositionsAvailable)
				{
					glm::dvec3 totalStep(0.0);
					for (size_t index = 1; index < slices.size(); ++index)
						totalStep += slices[index].imagePosition - slices[index - 1].imagePosition;
					const glm::dvec3 meanStep = totalStep / static_cast<double>(slices.size() - 1);
					summary.sliceStepVectorMm = { meanStep.x, meanStep.y, meanStep.z };

					// Every individual step must be within 1% (at least 0.01 mm) of the mean.
					const glm::dvec3 tolerance = glm::max(glm::dvec3(0.01), glm::abs(meanStep) * 0.01);
					for (size_t index = 1; index < slices.size(); ++index)
					{
						const glm::dvec3 step = slices[index].imagePosition - slices[index - 1].imagePosition;
						if (!glm::all(glm::lessThanEqual(glm::abs(step - meanStep), tolerance)))
							consistentGeometry = false;
					}
				}
				else
				{
					consistentGeometry = false;
				}
			}
		}
		else
		{
			consistentGeometry = false;
		}

		summary.hasConsistentGeometry = consistentGeometry &&
			summary.duplicatePositionCount == 0 &&
			summary.multiFrameInstanceCount == 0 &&
			uniqueCoordinates.size() == slices.size();
		return summary;
	}
}

bool DicomLoader::inspectFolder(
	const std::filesystem::path& folderPath,
	DicomFolderInspection& inspection,
	std::string& errorMessage)
{
	errorMessage.clear();
	if (folderPath.empty())
	{
		errorMessage = "Enter a folder path containing DICOM files.";
		return false;
	}

	std::error_code pathError;
	if (!std::filesystem::is_directory(folderPath, pathError) || pathError)
	{
		errorMessage = "The input path is not a readable folder.";
		return false;
	}

	DicomFolderInspection result;
	std::map<std::string, std::vector<SliceHeader>> groups;
	std::filesystem::recursive_directory_iterator iterator(folderPath, pathError);
	const std::filesystem::recursive_directory_iterator end;
	if (pathError)
	{
		errorMessage = "Could not open the selected folder.";
		return false;
	}

	for (; iterator != end; iterator.increment(pathError))
	{
		if (pathError)
		{
			errorMessage = "Could not scan every file in the selected folder.";
			return false;
		}
		if (!iterator->is_regular_file(pathError))
			continue;
		const std::string extension = iterator->path().extension().string();
		if (extension == ".txt" || extension == ".TXT" ||
			iterator->path().filename() == ".DS_Store")
			continue;

		SliceHeader slice;
		if (!readSlice(iterator->path(), slice))
		{
			++result.unreadableFiles;
			continue;
		}
		if (slice.modality != "CT")
		{
			++result.nonCtFiles;
			continue;
		}

		groups[acquisitionGroupKey(slice)].push_back(std::move(slice));
	}
	if (pathError)
	{
		errorMessage = "Could not scan every file in the selected folder.";
		return false;
	}
	if (groups.empty())
	{
		errorMessage = "No readable CT DICOM instances were found in this folder.";
		return false;
	}

	result.acquisitions.reserve(groups.size());
	for (auto& group : groups)
		result.acquisitions.push_back(summarizeAcquisition(group.second));

	std::sort(result.acquisitions.begin(), result.acquisitions.end(),
		[](const DicomAcquisitionSummary& left, const DicomAcquisitionSummary& right)
		{
			return left.label < right.label;
		});

	inspection = std::move(result);
	return true;
}

bool DicomLoader::decodeMonochromeSlice(
	const std::filesystem::path& filePath,
	DicomSlicePixels& slice,
	std::string& errorMessage)
{
	errorMessage.clear();
	gdcm::ImageReader reader;
	const std::string nativePath = filePath.string();
	reader.SetFileName(nativePath.c_str());
	if (!reader.Read())
	{
		errorMessage = "GDCM could not read image pixels from the selected DICOM file.";
		return false;
	}

	const gdcm::Image& image = reader.GetImage();
	const gdcm::PixelFormat& pixelFormat = image.GetPixelFormat();
	gdcm::StringFilter stringFilter;
	stringFilter.SetFile(reader.GetFile());
	const gdcm::DataSet& dataSet = reader.GetFile().GetDataSet();
	const double numberOfFrames = parseScalar(
		tagValue(stringFilter, dataSet, numberOfFramesTag), 1.0);
	if (numberOfFrames > 1.0 ||
		(image.GetNumberOfDimensions() > 2 && image.GetDimension(2) > 1))
	{
		errorMessage = "Multi-frame DICOM images are not supported.";
		return false;
	}
	if (pixelFormat.GetSamplesPerPixel() != 1)
	{
		errorMessage = "Only single-sample monochrome DICOM images are supported.";
		return false;
	}
	if (pixelFormat.GetPixelRepresentation() > 1)
	{
		errorMessage = "The DICOM Pixel Representation value is invalid.";
		return false;
	}
	const unsigned int bitsAllocated = pixelFormat.GetBitsAllocated();
	const unsigned int bitsStored = pixelFormat.GetBitsStored();
	const unsigned int highBit = pixelFormat.GetHighBit();
	if (bitsAllocated != 8 && bitsAllocated != 16)
	{
		errorMessage = "Bits Allocated is " + std::to_string(bitsAllocated) +
			"; only 8 or 16 bits per pixel are supported.";
		return false;
	}
	if (bitsStored == 0 || bitsStored > bitsAllocated || highBit >= bitsAllocated ||
		highBit + 1 < bitsStored)
	{
		errorMessage = "Invalid pixel format: Bits Stored " + std::to_string(bitsStored) +
			" / High Bit " + std::to_string(highBit) + " do not fit in Bits Allocated " +
			std::to_string(bitsAllocated) + ".";
		return false;
	}

	const std::string photometric = tagValue(
		stringFilter, dataSet, gdcm::Tag(0x0028, 0x0004));
	if (photometric != "MONOCHROME1" && photometric != "MONOCHROME2")
	{
		errorMessage = "Only MONOCHROME1 and MONOCHROME2 DICOM images are supported.";
		return false;
	}

	const unsigned int rows = image.GetRows();
	const unsigned int columns = image.GetColumns();
	if (rows == 0 || columns == 0)
	{
		errorMessage = "The DICOM image has invalid dimensions.";
		return false;
	}
	const size_t pixelCount = static_cast<size_t>(rows) * columns;
	const size_t bytesPerSample = bitsAllocated / 8;
	const size_t bufferLength = pixelCount * bytesPerSample;
	if (image.GetBufferLength() < bufferLength)
	{
		errorMessage = "The DICOM Pixel Data buffer is shorter than its image dimensions require.";
		return false;
	}

	std::vector<char> pixelBuffer(bufferLength);
	if (!image.GetBuffer(pixelBuffer.data()))
	{
		errorMessage = "GDCM could not decode the DICOM Pixel Data.";
		return false;
	}

	// Modality value (HU for CT) = stored value * Rescale Slope + Rescale Intercept.
	const double slope = image.GetSlope();
	const double intercept = image.GetIntercept();
	if (!std::isfinite(slope) || !std::isfinite(intercept))
	{
		errorMessage = "The DICOM rescale slope or intercept is not a finite number.";
		return false;
	}

	const std::vector<double> centers =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x1050)));
	const std::vector<double> widths =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x1051)));
	std::vector<double> paddingValues =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0120)));
	std::vector<double> paddingLimits =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0121)));
	// The padding tags have the ambiguous type "US or SS". For signed pixels a
	// value read as unsigned 16-bit (e.g. 63536) is really negative (-2000).
	if (pixelFormat.GetPixelRepresentation() == 1)
	{
		for (std::vector<double>* values : { &paddingValues, &paddingLimits })
			for (double& value : *values)
				if (value > 32767.0)
					value -= 65536.0;
	}

	DicomSlicePixels decoded;
	decoded.rows = rows;
	decoded.columns = columns;
	decoded.monochrome1 = photometric == "MONOCHROME1";
	decoded.modalityValues.resize(pixelCount);
	decoded.padding.hasPaddingValue = !paddingValues.empty();
	if (decoded.padding.hasPaddingValue)
		decoded.padding.paddingValueHu = paddingValues.front() * slope + intercept;
	decoded.padding.hasPaddingRange = !paddingValues.empty() && !paddingLimits.empty();
	if (decoded.padding.hasPaddingRange)
		decoded.padding.paddingLimitHu = paddingLimits.front() * slope + intercept;

	// Only Bits Stored bits (ending at High Bit) are meaningful; signed pixels
	// (Pixel Representation 1) are sign-extended from the top stored bit.
	const unsigned int lowBit = highBit + 1 - bitsStored;
	const std::uint32_t storedMask = (std::uint32_t{ 1 } << bitsStored) - 1;
	const std::uint32_t signBit = std::uint32_t{ 1 } << (bitsStored - 1);
	double minimumValue = std::numeric_limits<double>::max();
	double maximumValue = std::numeric_limits<double>::lowest();
	for (size_t index = 0; index < pixelCount; ++index)
	{
		std::uint32_t rawValue = 0;
		if (bitsAllocated == 8)
		{
			rawValue = static_cast<unsigned char>(pixelBuffer[index]);
		}
		else
		{
			std::uint16_t sample = 0;
			std::memcpy(&sample, pixelBuffer.data() + index * bytesPerSample, sizeof(sample));
			rawValue = sample;
		}

		const std::uint32_t storedBits = (rawValue >> lowBit) & storedMask;
		std::int32_t storedValue = static_cast<std::int32_t>(storedBits);
		if (pixelFormat.GetPixelRepresentation() == 1 && (storedBits & signBit))
			storedValue -= static_cast<std::int32_t>(std::uint32_t{ 1 } << bitsStored);

		bool isPadding = !paddingValues.empty() && storedValue == paddingValues.front();
		if (!paddingValues.empty() && !paddingLimits.empty())
		{
			const double lower = std::min(paddingValues.front(), paddingLimits.front());
			const double upper = std::max(paddingValues.front(), paddingLimits.front());
			isPadding = storedValue >= lower && storedValue <= upper;
		}

		// Padding was never measured by the scanner (outside the circular field
		// of view). Treating it as air means it does not absorb in the renderer.
		if (isPadding)
		{
			decoded.modalityValues[index] = kAirHu;
			++decoded.paddingPixelCount;
			continue;
		}

		const double modalityValue = storedValue * slope + intercept;
		decoded.modalityValues[index] = static_cast<float>(modalityValue);
		minimumValue = std::min(minimumValue, modalityValue);
		maximumValue = std::max(maximumValue, modalityValue);
	}
	decoded.hasNonPaddingPixels = minimumValue <= maximumValue;
	if (decoded.hasNonPaddingPixels)
	{
		decoded.minimumValue = minimumValue;
		decoded.maximumValue = maximumValue;
	}

	if (!centers.empty() && std::isfinite(centers.front()))
		decoded.windowCenter = centers.front();
	else
		decoded.windowCenter = minimumValue <= maximumValue
			? (minimumValue + maximumValue) * 0.5 : 0.0;
	if (!widths.empty() && std::isfinite(widths.front()) && widths.front() > 0.0)
		decoded.windowWidth = widths.front();
	else
		decoded.windowWidth = minimumValue <= maximumValue
			? std::max(1.0, maximumValue - minimumValue) : 1.0;

	slice = std::move(decoded);
	return true;
}

bool DicomLoader::assembleVolume(
	const DicomAcquisitionSummary& acquisition,
	DicomVolume& volume,
	std::string& errorMessage)
{
	errorMessage.clear();
	// The geometry (size, orientation, spacing, regular slice steps, no duplicates,
	// single-frame files) was validated once, during folder inspection.
	if (!acquisition.hasConsistentGeometry)
	{
		errorMessage = "The selected acquisition does not have consistent, regular slice geometry.";
		return false;
	}

	const size_t depth = acquisition.orderedFiles.size();
	const size_t sliceVoxelCount = static_cast<size_t>(acquisition.columns) * acquisition.rows;
	const size_t voxelCount = sliceVoxelCount * depth;

	DicomVolume assembled;
	assembled.width = acquisition.columns;
	assembled.height = acquisition.rows;
	assembled.depth = static_cast<unsigned int>(depth);
	assembled.originMm = acquisition.originMm;
	assembled.orientation = acquisition.orientation;
	assembled.sliceStepVectorMm = acquisition.sliceStepVectorMm;
	assembled.rowSpacingMm = acquisition.rowSpacingMm;
	assembled.columnSpacingMm = acquisition.columnSpacingMm;

	try
	{
		assembled.modalityValues.reserve(voxelCount);
	}
	catch (const std::bad_alloc&)
	{
		errorMessage = "Not enough memory to allocate the full-resolution CT volume.";
		return false;
	}

	double minimumValue = std::numeric_limits<double>::max();
	double maximumValue = std::numeric_limits<double>::lowest();
	for (size_t sliceIndex = 0; sliceIndex < depth; ++sliceIndex)
	{
		DicomSlicePixels decoded;
		std::string decodeError;
		bool decodedSuccessfully = false;
		try
		{
			decodedSuccessfully = decodeMonochromeSlice(
				acquisition.orderedFiles[sliceIndex], decoded, decodeError);
		}
		catch (const std::bad_alloc&)
		{
			errorMessage = "Not enough memory while decoding slice " +
				std::to_string(sliceIndex + 1) + " of " + std::to_string(depth) + ".";
			return false;
		}
		if (!decodedSuccessfully)
		{
			errorMessage = "Could not decode slice " + std::to_string(sliceIndex + 1) +
				" of " + std::to_string(depth) + ": " + decodeError;
			return false;
		}
		// Buffer-size safety, not a geometry check: every slice must add exactly
		// rows x columns values, otherwise the volume array would have the wrong
		// length and the GPU upload would read past its end.
		if (decoded.rows != acquisition.rows || decoded.columns != acquisition.columns)
		{
			errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
				" dimensions changed after folder inspection.";
			return false;
		}

		if (sliceIndex == 0)
			assembled.padding = decoded.padding;
		assembled.paddingVoxelCount += decoded.paddingPixelCount;
		if (decoded.hasNonPaddingPixels)
		{
			minimumValue = std::min(minimumValue, decoded.minimumValue);
			maximumValue = std::max(maximumValue, decoded.maximumValue);
		}
		try
		{
			assembled.modalityValues.insert(assembled.modalityValues.end(),
				decoded.modalityValues.begin(), decoded.modalityValues.end());
		}
		catch (const std::bad_alloc&)
		{
			errorMessage = "Not enough memory to assemble the full-resolution CT volume.";
			return false;
		}
	}

	assembled.hasNonPaddingVoxels = minimumValue <= maximumValue;
	if (assembled.hasNonPaddingVoxels)
	{
		assembled.minimumValue = minimumValue;
		assembled.maximumValue = maximumValue;
	}
	volume = std::move(assembled);
	return true;
}
