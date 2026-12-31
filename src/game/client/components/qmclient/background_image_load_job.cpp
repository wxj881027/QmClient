#include "background_image_load_job.h"

void CBackgroundImageLoadJob::Run()
{
	if(State() == STATE_ABORTED || !LoadBackgroundImageFile(m_pStorage, m_Path.c_str(), m_Image, this))
		return;
	if(State() == STATE_ABORTED)
		return;
	if(m_Image.m_Format != CImageInfo::FORMAT_RGBA)
		ConvertToRgba(m_Image);
	m_Success = m_Image.m_pData && m_Image.m_Format == CImageInfo::FORMAT_RGBA && State() != STATE_ABORTED;
}
