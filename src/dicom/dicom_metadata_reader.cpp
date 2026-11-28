#include "dicom_metadata_reader.h"

#include <gdcmImageReader.h>
#include <gdcmReader.h>
#include <gdcmStringFilter.h>
#include <gdcmTag.h>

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
	struct MetadataField
	{
		uint16_t group;
		uint16_t element;
	};

	// Header tags read during folder inspection (pixel decoding reads its own tags).
	const MetadataField metadataFields[] = {
		{ 0x0008, 0x0060 }, // Modality
		{ 0x0008, 0x103e }, // Series Description
		{ 0x0018, 0x1030 }, // Protocol Name
		{ 0x0020, 0x0012 }, // Acquisition Number
		{ 0x0020, 0x0011 }, // Series Number
		{ 0x0020, 0x0032 }, // Image Position (Patient)
		{ 0x0020, 0x0037 }, // Image Orientation (Patient)
		{ 0x0020, 0x0100 }, // Temporal Position Identifier
		{ 0x0028, 0x0008 }, // Number of Frames
		{ 0x0028, 0x0010 }, // Rows
		{ 0x0028, 0x0011 }, // Columns
		{ 0x0028, 0x0030 }  // Pixel Spacing (row spacing, then column spacing)
	};

	const gdcm::Tag seriesInstanceUidTag(0x0020, 0x000e);
	const gdcm::Tag modalityTag(0x0008, 0x0060);

	struct SliceMetadata
	{
		std::filesystem::path path;
		std::string seriesKey;
		std::map<std::string, std::string> values;
		std::vector<double> position;
		std::vector<double> orientation;
		double sliceCoordinate = 0.0;
		bool hasSliceCoordinate = false;
	};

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

	std::string tagKey(const MetadataField& field)
	{
		return std::to_string(field.group) + ":" + std::to_string(field.element);
	}

	std::string valueFor(const SliceMetadata& slice, uint16_t group, uint16_t element)
	{
		const std::string key = std::to_string(group) + ":" + std::to_string(element);
		const auto value = slice.values.find(key);
		return value == slice.values.end() ? std::string() : value->second;
	}

	std::string displayValue(const std::string& value)
	{
		return value.empty() ? "<not present>" : value;
	}

	bool readSlice(const std::filesystem::path& path, SliceMetadata& slice)
	{
		slice.path = path;
		std::set<gdcm::Tag> selectedTags = {
			seriesInstanceUidTag,
			modalityTag
		};
		for (const MetadataField& field : metadataFields)
			selectedTags.emplace(field.group, field.element);

		gdcm::Reader reader;
		const std::string nativePath = path.string();
		reader.SetFileName(nativePath.c_str());
		if (!reader.ReadSelectedTags(selectedTags))
			return false;

		const gdcm::File& file = reader.GetFile();
		const gdcm::DataSet& dataSet = file.GetDataSet();
		gdcm::StringFilter stringFilter;
		stringFilter.SetFile(file);

		slice.seriesKey = tagValue(stringFilter, dataSet, seriesInstanceUidTag);
		if (slice.seriesKey.empty())
			slice.seriesKey = path.parent_path().string();

		for (const MetadataField& field : metadataFields)
		{
			const gdcm::Tag tag(field.group, field.element);
			slice.values.emplace(tagKey(field), tagValue(stringFilter, dataSet, tag));
		}

		slice.position = parseComponents(valueFor(slice, 0x0020, 0x0032));
		slice.orientation = parseComponents(valueFor(slice, 0x0020, 0x0037));
		if (slice.position.size() == 3 && slice.orientation.size() == 6)
		{
			const double normalX = slice.orientation[1] * slice.orientation[5] -
				slice.orientation[2] * slice.orientation[4];
			const double normalY = slice.orientation[2] * slice.orientation[3] -
				slice.orientation[0] * slice.orientation[5];
			const double normalZ = slice.orientation[0] * slice.orientation[4] -
				slice.orientation[1] * slice.orientation[3];
			slice.sliceCoordinate = slice.position[0] * normalX +
				slice.position[1] * normalY + slice.position[2] * normalZ;
			slice.hasSliceCoordinate = std::isfinite(slice.sliceCoordinate);
		}

		return true;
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

	bool sameComponents(const std::vector<double>& left,
		const std::vector<double>& right, double tolerance)
	{
		if (left.size() != right.size())
			return false;
		for (size_t index = 0; index < left.size(); ++index)
		{
			if (std::abs(left[index] - right[index]) > tolerance)
				return false;
		}
		return true;
	}

	std::string acquisitionGroupKey(const SliceMetadata& slice)
	{
		const std::string acquisition = valueFor(slice, 0x0020, 0x0012);
		const std::string temporalPosition = valueFor(slice, 0x0020, 0x0100);
		return slice.seriesKey + '\x1f' +
			(acquisition.empty() ? "<unspecified>" : acquisition) + '\x1f' +
			(temporalPosition.empty() ? "<unspecified>" : temporalPosition);
	}

	std::string makeAcquisitionLabel(const std::vector<SliceMetadata>& slices)
	{
		const SliceMetadata& first = slices.front();
		std::ostringstream label;
		label << "CT";
		const std::string seriesNumber = valueFor(first, 0x0020, 0x0011);
		const std::string description = valueFor(first, 0x0008, 0x103e);
		const std::string protocol = valueFor(first, 0x0018, 0x1030);
		const std::string acquisition = valueFor(first, 0x0020, 0x0012);
		const std::string temporalPosition = valueFor(first, 0x0020, 0x0100);
		if (!seriesNumber.empty())
			label << " series " << seriesNumber;
		if (!description.empty())
			label << " - " << description;
		else if (!protocol.empty())
			label << " - " << protocol;
		label << " - acquisition " << displayValue(acquisition);
		if (!temporalPosition.empty())
			label << ", time " << temporalPosition;
		label << " (" << slices.size() << " slices)";
		return label.str();
	}

	DicomAcquisitionSummary summarizeAcquisition(std::vector<SliceMetadata>& slices)
	{
		DicomAcquisitionSummary summary;
		summary.sliceCount = slices.size();
		summary.label = makeAcquisitionLabel(slices);
		if (slices.empty())
			return summary;

		const auto firstPositioned = std::find_if(slices.begin(), slices.end(),
			[](const SliceMetadata& slice) { return slice.hasSliceCoordinate; });
		const bool hasOrientation = firstPositioned != slices.end() &&
			firstPositioned->orientation.size() == 6;
		const std::vector<double> referenceOrientation =
			hasOrientation ? firstPositioned->orientation : std::vector<double>();
		std::stable_sort(slices.begin(), slices.end(), [hasOrientation, &referenceOrientation](
			const SliceMetadata& left, const SliceMetadata& right)
		{
			const bool leftHasPosition = left.position.size() == 3;
			const bool rightHasPosition = right.position.size() == 3;
			if (leftHasPosition != rightHasPosition)
				return leftHasPosition;
			if (hasOrientation && leftHasPosition)
			{
				const double normalX = referenceOrientation[1] * referenceOrientation[5] -
					referenceOrientation[2] * referenceOrientation[4];
				const double normalY = referenceOrientation[2] * referenceOrientation[3] -
					referenceOrientation[0] * referenceOrientation[5];
				const double normalZ = referenceOrientation[0] * referenceOrientation[4] -
					referenceOrientation[1] * referenceOrientation[3];
				const double leftCoordinate = left.position[0] * normalX +
					left.position[1] * normalY + left.position[2] * normalZ;
				const double rightCoordinate = right.position[0] * normalX +
					right.position[1] * normalY + right.position[2] * normalZ;
				return leftCoordinate < rightCoordinate;
			}
			return left.path < right.path;
		});

		const SliceMetadata& first = slices.front();
		const double rowsValue = parseScalar(valueFor(first, 0x0028, 0x0010));
		const double columnsValue = parseScalar(valueFor(first, 0x0028, 0x0011));
		summary.rows = rowsValue > 0.0 ? static_cast<unsigned int>(rowsValue) : 0;
		summary.columns = columnsValue > 0.0 ? static_cast<unsigned int>(columnsValue) : 0;
		const std::vector<double> pixelSpacing =
			parseComponents(valueFor(first, 0x0028, 0x0030));
		if (pixelSpacing.size() == 2)
		{
			summary.rowSpacingMm = pixelSpacing[0];
			summary.columnSpacingMm = pixelSpacing[1];
		}
		if (hasOrientation)
		{
			for (size_t index = 0; index < summary.orientation.size(); ++index)
				summary.orientation[index] = referenceOrientation[index];
		}
		if (first.position.size() == 3)
		{
			for (size_t index = 0; index < summary.originMm.size(); ++index)
				summary.originMm[index] = first.position[index];
		}

		bool consistentGeometry = hasOrientation && first.position.size() == 3 &&
			summary.rows > 0 && summary.columns > 0 &&
			summary.rowSpacingMm > 0.0 && summary.columnSpacingMm > 0.0;
		std::vector<double> coordinates;
		std::vector<double> referenceSpacing = pixelSpacing;
		size_t multiFrameCount = 0;
		for (const SliceMetadata& slice : slices)
		{
			const double frameCount = parseScalar(valueFor(slice, 0x0028, 0x0008), 1.0);
			if (frameCount > 1.0)
				++multiFrameCount;

			consistentGeometry = consistentGeometry &&
				parseScalar(valueFor(slice, 0x0028, 0x0010)) == summary.rows &&
				parseScalar(valueFor(slice, 0x0028, 0x0011)) == summary.columns &&
				sameComponents(slice.orientation, referenceOrientation, 1e-4) &&
				sameComponents(parseComponents(valueFor(slice, 0x0028, 0x0030)),
					referenceSpacing, 1e-5) &&
				slice.position.size() == 3;

			summary.orderedFiles.push_back(slice.path);
			if (slice.hasSliceCoordinate)
				coordinates.push_back(slice.sliceCoordinate);
		}
		summary.multiFrameInstanceCount = multiFrameCount;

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
			if (uniqueCoordinates.size() >= 2 && referenceOrientation.size() == 6)
			{
				std::array<double, 3> totalStep{};
				bool allPositionsAvailable = true;
				for (size_t index = 1; index < slices.size(); ++index)
				{
					if (slices[index - 1].position.size() != 3 ||
						slices[index].position.size() != 3)
					{
						allPositionsAvailable = false;
						break;
					}
					for (size_t axis = 0; axis < totalStep.size(); ++axis)
						totalStep[axis] += slices[index].position[axis] -
							slices[index - 1].position[axis];
				}

				if (allPositionsAvailable)
				{
					const double intervalCount = static_cast<double>(slices.size() - 1);
					for (size_t axis = 0; axis < totalStep.size(); ++axis)
						summary.sliceStepVectorMm[axis] = totalStep[axis] / intervalCount;

					for (size_t index = 1; index < slices.size(); ++index)
					{
						for (size_t axis = 0; axis < totalStep.size(); ++axis)
						{
							const double step = slices[index].position[axis] -
								slices[index - 1].position[axis];
							const double tolerance = std::max(0.01,
								std::abs(summary.sliceStepVectorMm[axis]) * 0.01);
							if (std::abs(step - summary.sliceStepVectorMm[axis]) > tolerance)
								consistentGeometry = false;
						}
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

		consistentGeometry = consistentGeometry &&
			summary.duplicatePositionCount == 0 &&
			summary.multiFrameInstanceCount == 0 &&
			uniqueCoordinates.size() == slices.size();
		summary.hasConsistentGeometry = consistentGeometry;
		return summary;
	}
}

bool DicomMetadataReader::inspectFolder(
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
	std::map<std::string, std::vector<SliceMetadata>> groups;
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

		SliceMetadata slice;
		if (!readSlice(iterator->path(), slice))
		{
			++result.unreadableFiles;
			continue;
		}
		if (valueFor(slice, 0x0008, 0x0060) != "CT")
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

bool DicomMetadataReader::decodeMonochromeSlice(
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
		tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0008)), 1.0);
	if (numberOfFrames > 1.0 ||
		(image.GetNumberOfDimensions() > 2 && image.GetDimension(2) > 1))
	{
		errorMessage = "Multi-frame DICOM images are not supported in this slice-preview step.";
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
	if ((bitsAllocated != 8 && bitsAllocated != 16) ||
		bitsStored == 0 || bitsStored > bitsAllocated || highBit >= bitsAllocated ||
		highBit + 1 < bitsStored)
	{
		errorMessage = "Only 8-bit or 16-bit DICOM pixel samples are supported.";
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
	if (rows == 0 || columns == 0 ||
		static_cast<size_t>(columns) > std::numeric_limits<size_t>::max() / rows)
	{
		errorMessage = "The DICOM image has invalid dimensions.";
		return false;
	}
	const size_t pixelCount = static_cast<size_t>(rows) * columns;
	const size_t bytesPerSample = bitsAllocated / 8;
	if (pixelCount > std::numeric_limits<size_t>::max() / bytesPerSample)
	{
		errorMessage = "The DICOM image dimensions exceed the supported buffer size.";
		return false;
	}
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
	const std::vector<double> paddingValues =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0120)));
	const std::vector<double> paddingLimits =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0121)));

	DicomSlicePixels decoded;
	decoded.rows = rows;
	decoded.columns = columns;
	const std::vector<double> position =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0020, 0x0032)));
	const std::vector<double> orientation =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0020, 0x0037)));
	const std::vector<double> pixelSpacing =
		parseComponents(tagValue(stringFilter, dataSet, gdcm::Tag(0x0028, 0x0030)));
	if (position.size() == decoded.originMm.size())
		std::copy(position.begin(), position.end(), decoded.originMm.begin());
	if (orientation.size() == decoded.orientation.size())
		std::copy(orientation.begin(), orientation.end(), decoded.orientation.begin());
	if (pixelSpacing.size() == 2)
	{
		decoded.rowSpacingMm = pixelSpacing[0];
		decoded.columnSpacingMm = pixelSpacing[1];
	}
	decoded.hasGeometry = position.size() == decoded.originMm.size() &&
		orientation.size() == decoded.orientation.size() &&
		pixelSpacing.size() == 2 &&
		decoded.rowSpacingMm > 0.0 && decoded.columnSpacingMm > 0.0;
	decoded.monochrome1 = photometric == "MONOCHROME1";
	decoded.modalityValues.resize(pixelCount);
	decoded.paddingMask.assign(pixelCount, 0);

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

		const double modalityValue = storedValue * slope + intercept;
		decoded.modalityValues[index] = static_cast<float>(modalityValue);
		decoded.paddingMask[index] = isPadding ? 1 : 0;
		if (!isPadding)
		{
			minimumValue = std::min(minimumValue, modalityValue);
			maximumValue = std::max(maximumValue, modalityValue);
		}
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

bool DicomMetadataReader::assembleVolume(
	const DicomAcquisitionSummary& acquisition,
	DicomVolume& volume,
	std::string& errorMessage)
{
	errorMessage.clear();
	if (!acquisition.hasConsistentGeometry)
	{
		errorMessage = "The selected acquisition does not have consistent, regular slice geometry.";
		return false;
	}
	if (acquisition.orderedFiles.size() < 2 ||
		acquisition.orderedFiles.size() != acquisition.sliceCount)
	{
		errorMessage = "At least two spatially ordered single-frame slices are required.";
		return false;
	}
	if (acquisition.multiFrameInstanceCount != 0 ||
		acquisition.duplicatePositionCount != 0 ||
		acquisition.rows == 0 || acquisition.columns == 0 ||
		acquisition.rowSpacingMm <= 0.0 || acquisition.columnSpacingMm <= 0.0 ||
		acquisition.meanSliceSpacingMm <= 0.0)
	{
		errorMessage = "The acquisition contains unsupported frames, duplicate positions, or invalid dimensions/spacing.";
		return false;
	}

	const size_t width = acquisition.columns;
	const size_t height = acquisition.rows;
	const size_t depth = acquisition.orderedFiles.size();
	if (depth > std::numeric_limits<unsigned int>::max())
	{
		errorMessage = "The slice count exceeds the supported volume depth.";
		return false;
	}
	if (width > std::numeric_limits<size_t>::max() / height)
	{
		errorMessage = "The volume dimensions exceed the supported memory size.";
		return false;
	}
	const size_t sliceVoxelCount = width * height;
	if (depth > std::numeric_limits<size_t>::max() / sliceVoxelCount)
	{
		errorMessage = "The volume dimensions exceed the supported memory size.";
		return false;
	}
	const size_t voxelCount = sliceVoxelCount * depth;
	if (voxelCount > std::vector<float>().max_size() ||
		voxelCount > std::vector<unsigned char>().max_size())
	{
		errorMessage = "The volume exceeds the supported memory size.";
		return false;
	}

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
		assembled.paddingMask.reserve(voxelCount);
	}
	catch (const std::bad_alloc&)
	{
		errorMessage = "Not enough memory to allocate the full-resolution CT volume.";
		return false;
	}

	const double positionToleranceMm = std::max(
		0.02, acquisition.meanSliceSpacingMm * 0.01);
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
		if (!decoded.hasGeometry)
		{
			errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
				" is missing required patient-space geometry.";
			return false;
		}
		if (decoded.rows != acquisition.rows || decoded.columns != acquisition.columns)
		{
			errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
				" dimensions changed after folder inspection.";
			return false;
		}
		for (size_t index = 0; index < decoded.orientation.size(); ++index)
		{
			if (std::abs(decoded.orientation[index] - acquisition.orientation[index]) > 1e-4)
			{
				errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
					" orientation differs from the inspected acquisition.";
				return false;
			}
		}
		if (std::abs(decoded.rowSpacingMm - acquisition.rowSpacingMm) > 1e-5 ||
			std::abs(decoded.columnSpacingMm - acquisition.columnSpacingMm) > 1e-5)
		{
			errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
				" pixel spacing differs from the inspected acquisition.";
			return false;
		}
		for (size_t axis = 0; axis < decoded.originMm.size(); ++axis)
		{
			const double expectedPosition = acquisition.originMm[axis] +
				static_cast<double>(sliceIndex) * acquisition.sliceStepVectorMm[axis];
			if (std::abs(decoded.originMm[axis] - expectedPosition) > positionToleranceMm)
			{
				errorMessage = "Slice " + std::to_string(sliceIndex + 1) +
					" position does not fit the regular volume grid.";
				return false;
			}
		}

		for (size_t index = 0; index < sliceVoxelCount; ++index)
		{
			if (!decoded.paddingMask[index])
			{
				minimumValue = std::min<double>(minimumValue, decoded.modalityValues[index]);
				maximumValue = std::max<double>(maximumValue, decoded.modalityValues[index]);
			}
		}
		try
		{
			assembled.modalityValues.insert(assembled.modalityValues.end(),
				decoded.modalityValues.begin(), decoded.modalityValues.end());
			assembled.paddingMask.insert(assembled.paddingMask.end(),
				decoded.paddingMask.begin(), decoded.paddingMask.end());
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
