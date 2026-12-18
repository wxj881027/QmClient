#include "background_image_load_job.h"

#include <algorithm>
#include <cmath>

void CBackgroundImageLoadJob::Run()
{
	if(State() == STATE_ABORTED)
		return;
	if(!LoadBackgroundImageFile(m_pStorage, m_Path.c_str(), m_Image))
		return;
	if(State() == STATE_ABORTED)
		return;
	if(m_Image.m_Width > MAX_BACKGROUND_IMAGE_DIMENSION || m_Image.m_Height > MAX_BACKGROUND_IMAGE_DIMENSION)
	{
		const double Scale = std::min(
			(double)MAX_BACKGROUND_IMAGE_DIMENSION / (double)m_Image.m_Width,
			(double)MAX_BACKGROUND_IMAGE_DIMENSION / (double)m_Image.m_Height);
		const int NewWidth = std::max(1, (int)std::floor((double)m_Image.m_Width * Scale));
		const int NewHeight = std::max(1, (int)std::floor((double)m_Image.m_Height * Scale));
		ResizeImage(m_Image, NewWidth, NewHeight);
	}
	m_Success = m_Image.m_pData != nullptr && State() != STATE_ABORTED;
}
