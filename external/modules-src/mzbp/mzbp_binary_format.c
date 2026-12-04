// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binary print (mzbp) binary format compiler / serializer.
 *
 * Reconstructed from the M2461 vendor_dlkm mzbp.ko (no source available).
 */

#include "mzbp.h"

#define MZBP_BINARY_FORMAT_MAGIC 0x5a4d504242465241ULL
#define MZBP_BINARY_FORMAT_VERSION 1

static const size_t mzbp_date_type_dataoff_array[MZBP_DATA_TYPE_MAX] = {
	4, 4, 8, 8, 4,
};

static const char *const mzbp_date_type_name_array[MZBP_DATA_TYPE_MAX] = {
	"uint32", "int32", "uint64", "int64", "string",
};

static struct mzbp_binary_format_datatype default_datatypes[] = {
	{ MZBP_DATA_TYPE_STRING, "_f" },
};

struct mzbp_binary_format_build_parameter default_build_param = {
	0, 1, default_datatypes,
};

struct mzbp_binary_format_builder *alloc_mzbp_binary_format_builder(void)
{
	struct mzbp_binary_format_builder *builder;

	builder = kmalloc(sizeof(*builder), GFP_KERNEL);
	if (!builder) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	builder->entry_used_size = 0;
	builder->entry_alloc_size = 10;
	builder->entrys = builder->entrys_prealloc;
	memset(builder->entrys, 0, sizeof(builder->entrys_prealloc));

	return builder;
}

static void mzbp_binary_format_entrys_free(struct mzbp_binary_format_entry *entrys,
					   size_t count)
{
	size_t i;

	for (i = 0; i < count; i++) {
		if (entrys[i].name != entrys[i].name_prealloc) {
			kfree(entrys[i].name);
			entrys[i].name = NULL;
		}
	}
}

void free_mzbp_binary_format_builder(struct mzbp_binary_format_builder *builder)
{
	if (!builder)
		return;

	mzbp_binary_format_entrys_free(builder->entrys, builder->entry_used_size);

	if (builder->entrys != builder->entrys_prealloc) {
		kfree(builder->entrys);
		builder->entrys = NULL;
	}
	kfree(builder);
}

struct mzbp_binary_format *mzbp_binary_format_builder_build_format(
		struct mzbp_binary_format_builder *builder)
{
	struct mzbp_binary_format *format;
	size_t i, dataoff = 0;

	format = kmalloc(sizeof(*format) + builder->entry_used_size *
			 sizeof(struct mzbp_binary_format_entry), GFP_KERNEL);
	if (!format) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	format->has_string = 0;
	format->registered = 0;
	kref_init(&format->reference.kref);

	for (i = 0; i < builder->entry_used_size; i++) {
		struct mzbp_binary_format_entry *src = &builder->entrys[i];
		struct mzbp_binary_format_entry *dst = &format->entrys[i];
		char *name;
		size_t namesize;

		if (src->type == MZBP_DATA_TYPE_STRING)
			format->has_string = 1;

		namesize = strlen(src->name) + 1;
		if (namesize > sizeof(dst->name_prealloc)) {
			name = kmalloc(namesize, GFP_KERNEL);
			if (!name) {
				pr_err("%s: alloc memory failed.\n", __func__);
				pr_err("%s: alloc memory failed.\n", __func__);
				mzbp_binary_format_entrys_free(format->entrys, i);
				kfree(format);
				return NULL;
			}
		} else {
			name = dst->name_prealloc;
		}

		dst->type = src->type;
		memcpy(name, src->name, namesize);
		dst->name = name;
		dst->namesize = namesize;
		dst->dataoff = dataoff;

		if (src->type >= MZBP_DATA_TYPE_MAX)
			BUG();

		dataoff += mzbp_date_type_dataoff_array[src->type];
	}

	format->flags = 0;
	format->stringoff = dataoff;
	format->entry_used_size = builder->entry_used_size;

	{
		struct mzbp_binary_format_mgr *mgr;

		mgr = mzbp_binary_format_mgr_get_instance();
		format->mzid = mzbp_binary_format_mgr_alloc_format_mzid(mgr);
		mzbp_binary_format_mgr_put(mgr);
	}

	return format;
}

int mzbp_binary_format_builder_insert_datatype(struct mzbp_binary_format_builder *builder,
					       const char *name, enum mzbp_data_type datatype)
{
	size_t i;

	if (datatype >= MZBP_DATA_TYPE_MAX) {
		pr_err("%s: the data type was mistake..\n", __func__);
		return -EINVAL;
	}

	for (i = 0; i < builder->entry_used_size; i++) {
		if (!strcmp(builder->entrys[i].name, name)) {
			pr_err("%s: the name was same..\n", __func__);
			return -EINVAL;
		}
	}

	if (builder->entry_used_size == builder->entry_alloc_size) {
		struct mzbp_binary_format_entry *entrys;
		size_t newcount = builder->entry_alloc_size * 2;
		size_t newsize = newcount * sizeof(struct mzbp_binary_format_entry);

		entrys = kmalloc(newsize, GFP_KERNEL);
		if (!entrys) {
			pr_err("%s: alloc memory failed.\n", __func__);
			return -ENOMEM;
		}
		memset(entrys, 0, newsize);
		memcpy(entrys, builder->entrys,
		       builder->entry_used_size * sizeof(struct mzbp_binary_format_entry));

		for (i = 0; i < builder->entry_used_size; i++) {
			if (builder->entrys[i].name == builder->entrys[i].name_prealloc)
				entrys[i].name = entrys[i].name_prealloc;
		}

		if (builder->entrys != builder->entrys_prealloc)
			kfree(builder->entrys);
		builder->entrys = entrys;
		builder->entry_alloc_size = newcount;
	}

	{
		struct mzbp_binary_format_entry *entry;
		size_t namesize = strlen(name) + 1;
		char *dst;

		if (namesize > sizeof(builder->entrys[0].name_prealloc)) {
			dst = kmalloc(namesize, GFP_KERNEL);
			if (!dst) {
				pr_err("%s: alloc memory failed.\n", __func__);
				return -ENOMEM;
			}
		} else {
			size_t idx = builder->entry_used_size;

			dst = builder->entrys[idx].name_prealloc;
		}

		entry = &builder->entrys[builder->entry_used_size];
		entry->type = datatype;
		memcpy(dst, name, namesize);
		entry->name = dst;
		entry->namesize = namesize;
		builder->entry_used_size++;
	}

	return 0;
}

struct mzbp_binary_format *mzbp_binary_format_build_by_parameter(
		struct mzbp_logger *logger,
		struct mzbp_binary_format_build_parameter *param)
{
	struct mzbp_binary_format_builder *builder;
	struct mzbp_binary_format *format;
	size_t i;

	builder = alloc_mzbp_binary_format_builder();
	if (!builder) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	for (i = 0; i < param->count; i++) {
		if (mzbp_binary_format_builder_insert_datatype(builder,
				param->types[i].name, param->types[i].type) < 0) {
			free_mzbp_binary_format_builder(builder);
			return NULL;
		}
	}

	format = mzbp_binary_format_builder_build_format(builder);
	if (!format) {
		free_mzbp_binary_format_builder(builder);
		return NULL;
	}

	format->flags = param->flags;

	if (logger) {
		struct mzbp_binary_format_mgr *mgr;

		mgr = mzbp_binary_format_mgr_get_instance();
		if (mzbp_binary_format_mgr_insert(mgr, format) < 0) {
			mzbp_binary_format_mgr_put(mgr);
			mzbp_binary_format_put(format);
			free_mzbp_binary_format_builder(builder);
			return NULL;
		}
		mzbp_binary_format_mgr_put(mgr);
	}

	free_mzbp_binary_format_builder(builder);

	return format;
}

static void mzbp_binary_format_release(struct kref *kref)
{
	struct mzbp_binary_format *format = container_of(kref, struct mzbp_binary_format,
							 reference.kref);

	mzbp_binary_format_entrys_free(format->entrys, format->entry_used_size);
	kfree(format);
}

void mzbp_binary_format_put(struct mzbp_binary_format *format)
{
	kref_put(&format->reference.kref, mzbp_binary_format_release);
}

struct mzbp_binary_format *mzbp_binary_format_get(struct mzbp_binary_format *format)
{
	kref_get(&format->reference.kref);
	return format;
}

struct mzbp_binary_format *mzbp_binary_format_unserialize(const char *indata, const size_t indatalen)
{
	struct mzbp_binary_format_rawdata *rawdata = (void *)indata;
	struct mzbp_binary_format_builder *builder;
	struct mzbp_binary_format *format;
	size_t i, need;

	if (indatalen < sizeof(*rawdata) ||
	    rawdata->magic != MZBP_BINARY_FORMAT_MAGIC) {
		pr_err("%s: The magic was mistake.\n", __func__);
		return NULL;
	}
	if (rawdata->version != MZBP_BINARY_FORMAT_VERSION) {
		pr_err("%s: The version was mistake.\n", __func__);
		return NULL;
	}

	need = sizeof(*rawdata) +
		rawdata->entry_count * sizeof(struct mzbp_binary_format_entry_rawdata);
	if (need > indatalen) {
		pr_err("%s: The data length was mistake.\n", __func__);
		return NULL;
	}

	if (rawdata->entry_count && indata[indatalen - 1] != 0) {
		pr_err("%s: The data was mistake.\n", __func__);
		return NULL;
	}

	builder = alloc_mzbp_binary_format_builder();
	if (!builder) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	for (i = 0; i < rawdata->entry_count; i++) {
		struct mzbp_binary_format_entry_rawdata *entry =
			(struct mzbp_binary_format_entry_rawdata *)(indata + sizeof(*rawdata)) + i;

		if (entry->nameoff >= indatalen || entry->nameoff < need) {
			pr_err("%s: The nameoff was mistake..\n", __func__);
			free_mzbp_binary_format_builder(builder);
			return NULL;
		}
		if (mzbp_binary_format_builder_insert_datatype(builder,
				indata + entry->nameoff, entry->type) < 0) {
			free_mzbp_binary_format_builder(builder);
			return NULL;
		}
	}

	format = mzbp_binary_format_builder_build_format(builder);
	if (format)
		format->mzid = rawdata->mzid;

	free_mzbp_binary_format_builder(builder);

	return format;
}

static size_t mzbp_binary_format_serialize_bufsize_internal(struct mzbp_binary_format *format)
{
	size_t size = sizeof(struct mzbp_binary_format_rawdata);
	size_t i;

	for (i = 0; i < format->entry_used_size; i++)
		size += format->entrys[i].namesize +
			sizeof(struct mzbp_binary_format_entry_rawdata);

	return size;
}

size_t mzbp_binary_format_serialize_bufsize(struct mzbp_binary_format *format)
{
	return mzbp_binary_format_serialize_bufsize_internal(format);
}

size_t mzbp_binary_format_count(struct mzbp_binary_format *format)
{
	return format->entry_used_size;
}

int mzbp_binary_format_serialize(struct mzbp_binary_format *format, char *outdata,
				 size_t outdatalen)
{
	struct mzbp_binary_format_rawdata *rawdata = (void *)outdata;
	char *pos;
	size_t i;

	if (mzbp_binary_format_serialize_bufsize(format) > outdatalen) {
		pr_err("%s: The data length was mistake.\n", __func__);
		return -EINVAL;
	}

	rawdata->magic = MZBP_BINARY_FORMAT_MAGIC;
	rawdata->version = MZBP_BINARY_FORMAT_VERSION;
	rawdata->mzid = format->mzid;
	rawdata->entry_count = format->entry_used_size;

	pos = outdata + sizeof(*rawdata);
	{
		char *data = (char *)((struct mzbp_binary_format_entry_rawdata *)pos +
				      format->entry_used_size);

		for (i = 0; i < format->entry_used_size; i++) {
			struct mzbp_binary_format_entry_rawdata *entry =
				(struct mzbp_binary_format_entry_rawdata *)pos + i;

			entry->type = format->entrys[i].type;
			memcpy(data, format->entrys[i].name, format->entrys[i].namesize);
			entry->nameoff = data - outdata;
			data += format->entrys[i].namesize;
		}
	}

	return 0;
}

int mzbp_binary_format_iterator(struct mzbp_binary_format *format, void *params,
				mzbp_binary_format_iterator_callback callback)
{
	size_t i;
	int ret = 0;

	for (i = 0; i < format->entry_used_size; i++) {
		ret = callback(format, (char *)format->entrys[i].name,
			       format->entrys[i].type, params);
		if (ret < 0)
			return ret;
	}

	return ret;
}

void mzbp_binary_format_printstruct(struct mzbp_binary_format *format)
{
	size_t i;

	pr_info("mzid: 0x%llu (0x%x, 0x%x, 0x%x).\n",
		(unsigned long long)format->mzid.id,
		(uint32_t)format->mzid.id, (uint16_t)(format->mzid.id >> 32),
		(uint16_t)(format->mzid.id >> 48));
	pr_info("flags: 0x%lx.\n", format->flags);
	pr_info("has_string: %d.\n", (int)format->has_string);

	for (i = 0; i < format->entry_used_size; i++) {
		if (format->entrys[i].type >= MZBP_DATA_TYPE_MAX)
			BUG();
		pr_info("<%d> %s %s.\n", (int)i,
			mzbp_date_type_name_array[format->entrys[i].type],
			format->entrys[i].name);
	}
}

struct mzbp_binary_format_mgr *alloc_mzbp_binary_format_mgr(void)
{
	struct mzbp_binary_format_mgr *mgr;

	mgr = kmalloc(sizeof(*mgr), GFP_KERNEL);
	if (!mgr) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	if (open_mzbp_mzid_allocator(&mgr->mzid_allocator) < 0) {
		kfree(mgr);
		return NULL;
	}

	memset(&mgr->format_lists_lock, 0, sizeof(mgr->format_lists_lock));
	INIT_LIST_HEAD(&mgr->format_lists);
	kref_init(&mgr->reference.kref);

	return mgr;
}

mzid_t mzbp_binary_format_mgr_alloc_format_mzid(struct mzbp_binary_format_mgr *mgr)
{
	return mzbp_mzid_allocator_alloc_mzid(&mgr->mzid_allocator);
}

int mzbp_binary_format_mgr_insert(struct mzbp_binary_format_mgr *mgr,
				  struct mzbp_binary_format *format)
{
	unsigned long flags;

	if (format->registered)
		return 0;

	spin_lock_irqsave(&mgr->format_lists_lock.mtx, flags);
	if (!format->registered) {
		format->registered = 1;
		mzbp_binary_format_get(format);
		list_add_tail(&format->list, &mgr->format_lists);
	}
	spin_unlock_irqrestore(&mgr->format_lists_lock.mtx, flags);

	return 0;
}

struct mzbp_binary_format *mzbp_binary_format_mgr_lookup_and_get_format(
		struct mzbp_binary_format_mgr *mgr, mzid_t mzid)
{
	struct mzbp_binary_format *format;
	unsigned long flags;

	spin_lock_irqsave(&mgr->format_lists_lock.mtx, flags);
	list_for_each_entry(format, &mgr->format_lists, list) {
		if (format->mzid.id == mzid.id) {
			mzbp_binary_format_get(format);
			spin_unlock_irqrestore(&mgr->format_lists_lock.mtx, flags);
			return format;
		}
	}
	spin_unlock_irqrestore(&mgr->format_lists_lock.mtx, flags);

	return NULL;
}

struct mzbp_binary_format_mgr *mzbp_binary_format_mgr_get(struct mzbp_binary_format_mgr *mgr)
{
	kref_get(&mgr->reference.kref);
	return mgr;
}

static void mzbp_binary_format_mgr_release(struct kref *kref)
{
	struct mzbp_binary_format_mgr *mgr = container_of(kref, struct mzbp_binary_format_mgr,
							  reference.kref);
	struct mzbp_binary_format *format, *tmp;

	list_for_each_entry_safe(format, tmp, &mgr->format_lists, list) {
		list_del(&format->list);
		format->registered = 1;
		mzbp_binary_format_put(format);
	}

	close_mzbp_mzid_allocator(&mgr->mzid_allocator);
	kfree(mgr);
}

void mzbp_binary_format_mgr_put(struct mzbp_binary_format_mgr *mgr)
{
	kref_put(&mgr->reference.kref, mzbp_binary_format_mgr_release);
}

void mzbp_binary_format_mgr_iterator_start(struct mzbp_binary_format_mgr *mgr,
					   struct mzbp_binary_format_mgr_iterator *iterator)
{
	kref_get(&mgr->reference.kref);
	iterator->mgr = mgr;
	iterator->pos = NULL;
}

struct mzbp_binary_format *mzbp_binary_format_mgr_iterator_next(
		struct mzbp_binary_format_mgr_iterator *iterator,
		struct mzbp_binary_format **out)
{
	struct mzbp_binary_format *old, *new;
	unsigned long flags;

	spin_lock_irqsave(&iterator->mgr->format_lists_lock.mtx, flags);
	old = iterator->pos;
	if (!old) {
		if (list_empty(&iterator->mgr->format_lists)) {
			spin_unlock_irqrestore(&iterator->mgr->format_lists_lock.mtx, flags);
			return NULL;
		}
		new = list_first_entry(&iterator->mgr->format_lists,
				       struct mzbp_binary_format, list);
		mzbp_binary_format_get(new);
		iterator->pos = new;
		spin_unlock_irqrestore(&iterator->mgr->format_lists_lock.mtx, flags);
		if (out)
			*out = new;
		return new;
	}

	if (old->list.next == &iterator->mgr->format_lists) {
		spin_unlock_irqrestore(&iterator->mgr->format_lists_lock.mtx, flags);
		return NULL;
	}
	new = list_entry(old->list.next, struct mzbp_binary_format, list);
	mzbp_binary_format_get(new);
	iterator->pos = new;
	spin_unlock_irqrestore(&iterator->mgr->format_lists_lock.mtx, flags);
	mzbp_binary_format_put(old);
	if (out)
		*out = new;

	return new;
}

void mzbp_binary_format_mgr_iterator_end(struct mzbp_binary_format_mgr_iterator *iterator)
{
	if (iterator->pos)
		mzbp_binary_format_put(iterator->pos);
	iterator->pos = NULL;

	mzbp_binary_format_mgr_put(iterator->mgr);
	iterator->mgr = NULL;
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Even<chenyuwen1@meizu.com>");
